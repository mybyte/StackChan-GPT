// SPDX-License-Identifier: MIT
#include "prompt_store.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace prompt_store {
namespace {

constexpr char kName[] = "/system_prompt.txt";
constexpr std::string_view kBom = "\xef\xbb\xbf";
constexpr size_t kChunk = 1024;

std::string_view without_bom(std::string_view text)
{
    return text.substr(0, kBom.size()) == kBom ? text.substr(kBom.size()) : text;
}

bool whitespace(uint32_t c)
{
    return c <= 0x20 || c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}

// Accept normalized UTF-8 across arbitrary chunk boundaries. FNV-1a is a
// read-back checksum, so verifying a large write needs only one small buffer.
struct Validator {
    uint32_t checksum = 2166136261u;
    uint32_t code = 0, minimum = 0;
    unsigned remaining = 0;
    bool first = true, has_text = false;

    bool append(std::string_view chunk)
    {
        for (unsigned char byte : chunk) {
            checksum = (checksum ^ byte) * 16777619u;
            if (remaining) {
                if ((byte & 0xc0) != 0x80) return false;
                code = (code << 6) | (byte & 0x3f);
                if (--remaining) continue;
                if (code < minimum || (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) return false;
            } else if (byte >= 0x80) {
                if (byte < 0xc2 || byte > 0xf4) return false;
                remaining = byte < 0xe0 ? 1 : byte < 0xf0 ? 2 : 3;
                minimum = remaining == 1 ? 0x80 : remaining == 2 ? 0x800 : 0x10000;
                code = byte & (0x3f >> remaining);
                continue;
            } else {
                code = byte;
                if (code < 0x20 && code != '\t' && code != '\r' && code != '\n') return false;
            }
            if (first && code == 0xfeff) return false;  // duplicate BOM
            first = false;
            if (!whitespace(code)) has_text = true;
        }
        return true;
    }

    bool complete() const { return has_text && !remaining; }
};

Status inspect(const std::string& path, size_t& length)
{
    struct stat info{};
    if (stat(path.c_str(), &info) != 0) return errno == ENOENT ? Status::Missing : Status::Error;
    if ((info.st_mode & S_IFMT) != S_IFREG) return Status::Error;
    if (static_cast<uint64_t>(info.st_size) > SIZE_MAX) return Status::TooLarge;
    length = static_cast<size_t>(info.st_size);
    return Status::Ready;
}

template <typename Reader>
Status with_file(const char* mount, Reader reader)
{
    if (!mount || !*mount) return Status::Unavailable;
    const std::string path = std::string(mount) + kName;
    const auto backup = path + ".bak";
    size_t length = 0;
    auto state = inspect(path, length);
    // FAT cannot replace an existing name. A power cut between renames leaves
    // the previous complete prompt in .bak. A .tmp alone might be truncated.
    const bool recover = state == Status::Missing;
    if (recover) state = inspect(backup, length);
    if (state != Status::Ready) return state;
    FILE* file = std::fopen((recover ? backup : path).c_str(), "rb");
    if (!file) return Status::Error;
    const auto result = reader(file, length);
    if (std::fclose(file) != 0) return Status::Error;
    if (recover && result == Status::Ready) std::rename(backup.c_str(), path.c_str());
    return result;
}

template <typename Consume>
Status chunks(FILE* file, size_t length, char (&buffer)[kChunk], Consume consume)
{
    for (size_t left = length; left;) {
        const auto count = std::min(left, sizeof(buffer));
        if (std::fread(buffer, 1, count, file) != count) return Status::Error;
        std::string_view text(buffer, count);
        if (left == length) text = without_bom(text);
        const auto status = consume(text);
        if (status != Status::Ready) return status;
        left -= count;
    }
    return std::fgetc(file) == EOF && !std::ferror(file) ? Status::Ready : Status::Error;
}

Status validate_file(FILE* file, size_t length, char (&buffer)[kChunk], Validator& check, const Expired& expired)
{
    const auto status = chunks(file, length, buffer, [&](std::string_view text) {
        if (expired && expired()) return Status::Error;
        return check.append(text) ? Status::Ready : Status::Invalid;
    });
    if (status != Status::Ready) return status;
    return check.complete() ? Status::Ready : Status::Invalid;
}

Status stage(const std::string& path, size_t size, const std::function<int(char*, size_t)>& receive,
             const Expired& expired)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return Status::Error;
    char buffer[kChunk];
    Status status = Status::Ready;
    Validator input;
    size_t written = 0;
    while (size) {
        const auto count = std::min(size, sizeof(buffer));
        size_t used = 0;
        while (used < count) {
            if (expired && expired()) break;
            const auto received = receive(buffer + used, count - used);
            if (received <= 0 || static_cast<size_t>(received) > count - used) break;
            used += static_cast<size_t>(received);
        }
        if (used != count) {
            status = Status::Error;
            break;
        }
        std::string_view text(buffer, count);
        if (!written) text = without_bom(text);
        if (!input.append(text)) {
            status = Status::Invalid;
            break;
        }
        if (std::fwrite(text.data(), 1, text.size(), file) != text.size()) {
            status = Status::Error;
            break;
        }
        written += text.size();
        size -= count;
    }
    if (status == Status::Ready && !input.complete()) status = Status::Invalid;
    if (status == Status::Ready && std::fflush(file) != 0) status = Status::Error;
#ifdef _WIN32
    if (status == Status::Ready && _commit(_fileno(file)) != 0) status = Status::Error;
#else
    if (status == Status::Ready && fsync(fileno(file)) != 0) status = Status::Error;
#endif
    if (std::fclose(file) != 0) return Status::Error;
    if (status != Status::Ready) return status;

    file = std::fopen(path.c_str(), "rb");
    if (!file) return Status::Error;
    Validator check;
    const bool verified = validate_file(file, written, buffer, check, expired) == Status::Ready &&
                          input.checksum == check.checksum;
    return std::fclose(file) == 0 && verified ? Status::Ready : Status::Error;
}

}  // namespace

bool valid(std::string_view text)
{
    Validator check;
    return check.append(without_bom(text)) && check.complete();
}

Status read(const char* mount, std::string& out, size_t max_bytes)
{
    out.clear();
    const auto result = with_file(mount, [&](FILE* file, size_t length) {
        if (length > out.max_size() || (length > max_bytes && length - max_bytes > kBom.size())) {
            return Status::TooLarge;
        }
        out.resize(length);
        if (std::fread(out.data(), 1, length, file) != length || std::fgetc(file) != EOF || std::ferror(file)) {
            return Status::Error;
        }
        if (without_bom(out).size() > max_bytes) return Status::TooLarge;
        if (!valid(out)) return Status::Invalid;
        if (out.compare(0, kBom.size(), kBom) == 0) out.erase(0, kBom.size());
        return Status::Ready;
    });
    if (result != Status::Ready) out.clear();
    return result;
}

Status read_stream(const char* mount, const std::function<bool(const char*, size_t)>& send, const Expired& expired)
{
    return with_file(mount, [&](FILE* file, size_t length) {
        char buffer[kChunk];
        Validator check;
        const auto status = validate_file(file, length, buffer, check, expired);
        if (status != Status::Ready || !send) return status;
        if (std::fseek(file, 0, SEEK_SET) != 0) return Status::Error;
        return chunks(file, length, buffer, [&](std::string_view text) {
            if (expired && expired()) return Status::Error;
            return send(text.data(), text.size()) ? Status::Ready : Status::Error;
        });
    });
}

Status probe(const char* mount)
{
    return read_stream(mount, {});
}

bool migrate(const char* mount, std::string_view legacy)
{
    if (!valid(legacy)) return false;
    legacy = without_bom(legacy);
    std::string current;
    const auto status = read(mount, current, legacy.size());
    if (status == Status::Missing) return write(mount, legacy) == Status::Ready;
    return status == Status::Ready && current == legacy;
}

Status write_stream(const char* mount, size_t size, const std::function<int(char*, size_t)>& receive,
                    const Expired& expired)
{
    if (!mount || !*mount) return Status::Unavailable;
    if (!size) return Status::Invalid;
    if (!receive) return Status::Error;
    const std::string path = std::string(mount) + kName;
    const auto tmp = path + ".tmp";
    const auto backup = path + ".bak";
    size_t length = 0;
    const auto current = inspect(path, length);
    if (current != Status::Ready && current != Status::Missing) return current;
    const auto status = stage(tmp, size, receive, expired);
    if (status != Status::Ready) {
        unlink(tmp.c_str());
        return status;
    }
    if (current == Status::Ready &&
        ((unlink(backup.c_str()) != 0 && errno != ENOENT) || std::rename(path.c_str(), backup.c_str()) != 0)) {
        unlink(tmp.c_str());
        return Status::Error;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::rename(backup.c_str(), path.c_str());
        unlink(tmp.c_str());
        return Status::Error;
    }
    unlink(backup.c_str());
    return Status::Ready;
}

Status write(const char* mount, std::string_view text)
{
    return write_stream(mount, text.size(), [&](char* out, size_t size) {
        std::memcpy(out, text.data(), size);
        text.remove_prefix(size);
        return static_cast<int>(size);
    });
}

}  // namespace prompt_store
