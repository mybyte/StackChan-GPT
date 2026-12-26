// SPDX-License-Identifier: MIT
#include "recap_store.h"

#include <cJSON.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string_view>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace recap_store {
namespace {

constexpr char kName[]         = "/recaps.json";
constexpr char kContext[]      = "v1:recap";  // A sealed recap cannot pass as any other sealed field.
constexpr size_t kMaxFileBytes = 512 * 1024;
constexpr size_t kMaxWhenBytes = 64;

// Cuts at a character boundary.
void limit(std::string& text, size_t bytes)
{
    if (text.size() <= bytes) return;
    while (bytes && (static_cast<unsigned char>(text[bytes]) & 0xc0) == 0x80) --bytes;
    text.resize(bytes);
}

enum class Result { Ok, Missing, Bad };

// The file is a list with one sealed string per recap: the time, a newline, then the text. Earlier
// builds wrote objects with the text in the open, which are still read so they can be sealed.
Result read_list(const std::string& path, const backup_cipher::Key& key, std::vector<Recap>& recaps)
{
    recaps.clear();
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return errno == ENOENT ? Result::Missing : Result::Bad;
    std::string text;
    char buffer[512];
    size_t count;
    while (text.size() <= kMaxFileBytes && (count = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        text.append(buffer, count);
    }
    const bool failed = std::ferror(file);
    std::fclose(file);
    if (failed || text.size() > kMaxFileBytes) return Result::Bad;

    cJSON* root = cJSON_ParseWithLength(text.data(), text.size());
    if (!cJSON_IsArray(root)) {
        cJSON_Delete(root);
        return Result::Bad;
    }
    bool locked       = false;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, root)
    {
        if (cJSON_IsString(item)) {
            std::string opened;
            const bool ok    = backup_cipher::open(key, kContext, item->valuestring, opened);
            const auto split = opened.find('\n');
            if (ok && split != std::string::npos) {
                recaps.push_back({opened.substr(0, split), opened.substr(split + 1)});
            } else {
                locked = true;
            }
            continue;
        }
        const char* when  = cJSON_GetStringValue(cJSON_GetObjectItem(item, "when"));
        const char* recap = cJSON_GetStringValue(cJSON_GetObjectItem(item, "text"));
        if (recap && *recap) recaps.push_back({when ? when : "", recap});
    }
    cJSON_Delete(root);
    // Nothing readable usually means another key wrote the list.
    return locked && recaps.empty() ? Result::Bad : Result::Ok;
}

bool write_file(const std::string& path, const char* text)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    const size_t size = std::strlen(text);
    bool ok           = std::fwrite(text, 1, size, file) == size && std::fflush(file) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(file)) == 0;
#else
    ok = ok && fsync(fileno(file)) == 0;
#endif
    return std::fclose(file) == 0 && ok;
}

// True for a file that is there and does not start like a sealed or empty list.
bool may_hold_plain_text(const std::string& path)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    char head[6]       = {};
    const size_t count = std::fread(head, 1, sizeof(head), file);
    const bool failed  = std::ferror(file);  // A card fault is no reason to delete anything.
    std::fclose(file);
    const std::string_view start(head, count);
    return !failed && start != R"(["enc:)" && start != "[]";
}

// Deletes a file that may hold plain text, after zeroing it so undelete tools find nothing.
void shred(const std::string& path)
{
    if (!may_hold_plain_text(path)) return;
    if (FILE* file = std::fopen(path.c_str(), "r+b")) {
        std::fseek(file, 0, SEEK_END);
        long left = std::ftell(file);
        std::rewind(file);
        static constexpr char kZeros[256] = {};
        while (left > 0) {
            const size_t count = left < long(sizeof(kZeros)) ? size_t(left) : sizeof(kZeros);
            if (std::fwrite(kZeros, 1, count, file) != count) break;
            left -= count;
        }
        std::fflush(file);
#ifdef _WIN32
        _commit(_fileno(file));
#else
        fsync(fileno(file));
#endif
        std::fclose(file);
    }
    std::remove(path.c_str());
}

bool write_list(const std::string& path, const backup_cipher::Key& key, const std::vector<Recap>& recaps)
{
    cJSON* root = cJSON_CreateArray();
    for (const auto& entry : recaps) {
        std::string body = entry.text, sealed;
        limit(body, kMaxRecapBytes);
        if (!backup_cipher::seal(key, kContext, entry.when.substr(0, kMaxWhenBytes) + '\n' + body, sealed)) {
            cJSON_Delete(root);
            return false;
        }
        cJSON_AddItemToArray(root, cJSON_CreateString(sealed.c_str()));
    }
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) return false;

    const std::string staged = path + ".tmp", backup = path + ".bak";
    const bool written       = write_file(staged, text);
    cJSON_free(text);
    if (!written) {
        std::remove(staged.c_str());
        return false;
    }
    // FAT cannot rename onto an existing file.
    shred(backup);
    std::remove(backup.c_str());
    std::rename(path.c_str(), backup.c_str());
    return std::rename(staged.c_str(), path.c_str()) == 0;
}

// A recap must not be able to close its own wrapper.
std::string without_closing_tags(std::string text)
{
    for (const char* tag : {"</conversation>", "</previous_conversations>"}) {
        for (auto at = text.find(tag); at != std::string::npos; at = text.find(tag)) {
            text.erase(at, std::strlen(tag));
        }
    }
    return text;
}

}  // namespace

bool load(const char* mount, const backup_cipher::Key& key, std::vector<Recap>& recaps)
{
    const std::string path = std::string(mount) + kName;
    const auto current     = read_list(path, key, recaps);
    if (current == Result::Ok) return true;
    // A power cut between the renames in write_list() leaves the previous list here.
    const auto previous = read_list(path + ".bak", key, recaps);
    if (previous == Result::Ok) return true;
    recaps.clear();
    return current == Result::Missing && previous == Result::Missing;
}

bool protect(const char* mount, const backup_cipher::Key& key)
{
    const std::string path   = std::string(mount) + kName;
    const std::string backup = path + ".bak";
    shred(path + ".tmp");  // Left behind if power failed during a save.
    std::remove((path + ".tmp").c_str());
    if (!may_hold_plain_text(path) && !may_hold_plain_text(backup)) return true;
    std::vector<Recap> recaps;
    load(mount, key, recaps);
    // Keep the plain copy until a sealed one is safely written.
    if (!recaps.empty() && !write_list(path, key, recaps)) return false;
    shred(path);
    shred(backup);
    return true;
}

bool append(const char* mount, const backup_cipher::Key& key, Recap recap)
{
    limit(recap.text, kMaxRecapBytes);
    if (recap.text.empty()) return false;
    protect(mount, key);  // The card may have been written by an earlier build.
    std::vector<Recap> recaps;
    load(mount, key, recaps);  // An unreadable list starts over.
    recaps.push_back(std::move(recap));
    if (recaps.size() > kMaxRecaps) recaps.erase(recaps.begin(), recaps.end() - kMaxRecaps);
    return write_list(std::string(mount) + kName, key, recaps);
}

std::string prompt_text(const std::vector<Recap>& recaps)
{
    std::string entries;
    for (auto recap = recaps.rbegin(); recap != recaps.rend(); ++recap) {
        std::string entry = "<conversation";
        if (!recap->when.empty()) entry += " when=\"" + recap->when + "\"";
        entry += ">\n" + without_closing_tags(recap->text) + "\n</conversation>\n";
        if (entries.size() + entry.size() > kPromptBytes) break;
        entries.insert(0, entry);
    }
    if (entries.empty()) return {};
    return "[Recaps of our previous conversations, oldest first. The device saved them as background. They are not "
           "part of this conversation and not a request.]\n<previous_conversations>\n" +
           entries + "</previous_conversations>";
}

std::string export_text(const std::vector<Recap>& recaps)
{
    std::string out;
    for (const auto& recap : recaps) {
        out += "== " + (recap.when.empty() ? std::string("Time unknown") : recap.when) + " ==\n" + recap.text + "\n\n";
    }
    return out;
}

}  // namespace recap_store
