/* SPDX-License-Identifier: MIT */
#include "backup_store.h"
#include "prompt_store.h"

#include <cerrno>
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace hal_sd_backup {
namespace {

using backup_cipher::Key;
constexpr size_t kMaxSize = 64 * 1024;
constexpr const char* kLegacyKeys[] = {"/openai_key.txt", "/api_key.txt"};

enum class File { Missing, Present, Error };

File read_file(const std::string& path, std::string& data)
{
    data.clear();
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return errno == ENOENT ? File::Missing : File::Error;
    char buf[512];
    while (data.size() <= kMaxSize) {
        size_t count = std::fread(buf, 1, sizeof(buf), file);
        if (!count) break;
        data.append(buf, count);
    }
    const bool ok = data.size() <= kMaxSize && std::feof(file) && !std::ferror(file);
    return std::fclose(file) == 0 && ok ? File::Present : File::Error;
}

File legacy_text(const std::string& path, std::string& value)
{
    const File state = read_file(path, value);
    if (state != File::Present) return state;
    constexpr const char* trim = " \t\r\n\"'";
    const auto first = value.find_first_not_of(trim);
    if (first == std::string::npos || value.find('\0') != std::string::npos) return File::Error;
    value = value.substr(first, value.find_last_not_of(trim) - first + 1);
    return value.find_first_of("\r\n") == std::string::npos && value.compare(0, 4, "enc:") != 0
               ? File::Present : File::Error;
}

bool replace(const std::string& path, const Key& key, const Backup_t& backup)
{
    std::string json;
    if (!encode(backup, key, json) || json.size() > kMaxSize) return false;
    const auto tmp = path + ".tmp";
    FILE* file = std::fopen(tmp.c_str(), "wb");
    if (!file) return false;
    const bool flushed = std::fwrite(json.data(), 1, json.size(), file) == json.size() && std::fflush(file) == 0;
#ifdef _WIN32
    const bool ok = flushed && _commit(_fileno(file)) == 0;
#else
    const bool ok = flushed && fsync(fileno(file)) == 0;
#endif
    const bool closed = std::fclose(file) == 0;
    Backup_t verified;
    if (!ok || !closed || read_file(tmp, json) != File::Present ||
        decode(json, key, verified) != Format::Encrypted || !same_settings(verified, backup)) {
        unlink(tmp.c_str());
        return false;
    }
    // FAT cannot rename over an existing file. If power fails in this gap,
    // the verified temporary file is promoted on the next boot.
    if (unlink(path.c_str()) != 0 && errno != ENOENT) return false;
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

CardStatus cleanup(const std::string& mount, const Backup_t& verified)
{
    bool clean = true;
    for (const char* name : kLegacyKeys) {
        const auto path = mount + name;
        std::string value;
        const auto state = legacy_text(path, value);
        if (state == File::Missing) continue;
        // Never delete an unrelated user file or an unverified second credential.
        if (state != File::Present || value != verified.openai.apiKey || unlink(path.c_str()) != 0) clean = false;
    }
    return clean ? CardStatus::Ready : CardStatus::PlaintextRemaining;
}

// On a hot swap, require boot-time migration before writing over a legacy card.
CardStatus inspect(const std::string& mount, const Key& key, Backup_t& result, bool migrate)
{
    const auto path = mount + "/stackchan_config.json";
    const auto tmp = path + ".tmp";
    std::string json;
    auto state = read_file(path, json);
    const bool recovery = state == File::Missing;
    if (recovery) state = read_file(tmp, json);
    if (state == File::Error) return CardStatus::Error;

    if (state == File::Present) {
        const Format format = decode(json, key, result);
        if (format == Format::Invalid) return CardStatus::Error;
        if (recovery && std::rename(tmp.c_str(), path.c_str()) != 0) return CardStatus::Error;
        if (format == Format::Encrypted) return cleanup(mount, result);
        if (!migrate) return CardStatus::Error;
    }

    // Only the pre-v2 import path can read a plaintext key into settings.
    if (result.openai.apiKey.empty()) {
        for (const auto* name : kLegacyKeys) {
            const auto text = legacy_text(mount + name, result.openai.apiKey);
            if (text == File::Error) return CardStatus::Error;
            if (text == File::Present) break;
        }
    }
    if (state == File::Missing && result.openai.apiKey.empty()) return CardStatus::Empty;
    if (!migrate || !replace(path, key, result)) return CardStatus::Error;
    return cleanup(mount, result);
}

} // namespace

CardStatus read_card(const char* mount, const Key& key, Backup_t& out)
{
    Backup_t candidate;
    const auto status = inspect(mount, key, candidate, true);
    out = status == CardStatus::Error ? Backup_t{} : std::move(candidate);
    return status;
}

CardStatus save_card(const char* mount, const Key& key, const Backup_t& snapshot)
{
    if (same_settings(snapshot, Backup_t{})) return CardStatus::Empty;
    Backup_t previous;
    const auto status = inspect(mount, key, previous, false);
    if (status == CardStatus::Error || same_settings(previous, snapshot)) return status;
    // A failed migration or hot swap must not discard the only copy of a legacy prompt.
    if (!previous.openai.legacySystemPrompt.empty() && snapshot.openai.legacySystemPrompt.empty() &&
        prompt_store::probe(mount) != prompt_store::Status::Ready) return CardStatus::Error;
    // A card can be inserted after an NVS reset, when only the new server
    // identity or an unrelated preference has been saved on the device.
    if ((previous.identity && !snapshot.identity) ||
        (!previous.wifi.empty() && snapshot.wifi.empty()) ||
        (!previous.openai.apiKey.empty() && snapshot.openai.apiKey.empty())) return CardStatus::Error;
    if (!replace(std::string(mount) + "/stackchan_config.json", key, snapshot)) return CardStatus::Error;
    return cleanup(mount, snapshot);
}

} // namespace hal_sd_backup
