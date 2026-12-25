// SPDX-License-Identifier: MIT
#include "recap_store.h"

#include <cJSON.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace recap_store {
namespace {

constexpr char kName[]         = "/recaps.json";
constexpr size_t kMaxFileBytes = 512 * 1024;

// Cuts at a character boundary.
void limit(std::string& text, size_t bytes)
{
    if (text.size() <= bytes) return;
    while (bytes && (static_cast<unsigned char>(text[bytes]) & 0xc0) == 0x80) --bytes;
    text.resize(bytes);
}

enum class Result { Ok, Missing, Bad };

Result read_list(const std::string& path, std::vector<Recap>& recaps)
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
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, root)
    {
        const char* when  = cJSON_GetStringValue(cJSON_GetObjectItem(item, "when"));
        const char* recap = cJSON_GetStringValue(cJSON_GetObjectItem(item, "text"));
        if (recap && *recap) recaps.push_back({when ? when : "", recap});
    }
    cJSON_Delete(root);
    return Result::Ok;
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

bool load(const char* mount, std::vector<Recap>& recaps)
{
    const std::string path = std::string(mount) + kName;
    const auto current     = read_list(path, recaps);
    if (current == Result::Ok) return true;
    // A power cut between the renames in append() leaves the previous list here.
    const auto previous = read_list(path + ".bak", recaps);
    if (previous == Result::Ok) return true;
    recaps.clear();
    return current == Result::Missing && previous == Result::Missing;
}

bool append(const char* mount, Recap recap)
{
    limit(recap.text, kMaxRecapBytes);
    if (recap.text.empty()) return false;
    std::vector<Recap> recaps;
    load(mount, recaps);  // An unreadable list starts over.
    recaps.push_back(std::move(recap));
    if (recaps.size() > kMaxRecaps) recaps.erase(recaps.begin(), recaps.end() - kMaxRecaps);

    cJSON* root = cJSON_CreateArray();
    for (const auto& entry : recaps) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "when", entry.when.c_str());
        cJSON_AddStringToObject(item, "text", entry.text.c_str());
        cJSON_AddItemToArray(root, item);
    }
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) return false;

    const std::string path   = std::string(mount) + kName;
    const std::string staged = path + ".tmp", backup = path + ".bak";
    const bool written       = write_file(staged, text);
    cJSON_free(text);
    if (!written) {
        std::remove(staged.c_str());
        return false;
    }
    // FAT cannot rename onto an existing file.
    std::remove(backup.c_str());
    std::rename(path.c_str(), backup.c_str());
    return std::rename(staged.c_str(), path.c_str()) == 0;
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
