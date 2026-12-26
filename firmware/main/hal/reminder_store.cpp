// SPDX-License-Identifier: MIT
#include "reminder_store.h"

#include "board/sd_card.h"
#include "hal_sd_backup.h"

#include <cerrno>
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace reminder_store {
namespace {

constexpr char kName[]    = "/timers.enc";
constexpr char kContext[] = "v1:timers";
constexpr size_t kMaxFileBytes = 2 * kMaxBytes + 128;  // Hex ciphertext plus envelope.

Status read_file(const std::string& path, const backup_cipher::Key& key, std::string& json)
{
    json.clear();
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return errno == ENOENT ? Status::Missing : Status::Error;
    std::string sealed;
    char buffer[512];
    size_t count;
    while (sealed.size() <= kMaxFileBytes && (count = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        sealed.append(buffer, count);
    }
    const bool ok = std::feof(file) && !std::ferror(file) && sealed.size() <= kMaxFileBytes;
    if (std::fclose(file) != 0 || !ok || !backup_cipher::open(key, kContext, sealed, json) || json.empty()) {
        return Status::Error;
    }
    return Status::Success;
}

bool stage(const std::string& tmp, const backup_cipher::Key& key, const std::string& json)
{
    std::string sealed;
    if (!backup_cipher::seal(key, kContext, json, sealed)) return false;
    FILE* file = std::fopen(tmp.c_str(), "wb");
    if (!file) return false;
    bool ok = std::fwrite(sealed.data(), 1, sealed.size(), file) == sealed.size() && std::fflush(file) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(file)) == 0;
#else
    ok = ok && fsync(fileno(file)) == 0;
#endif
    if (std::fclose(file) != 0 || !ok) return false;
    std::string verified;
    return read_file(tmp, key, verified) == Status::Success && verified == json;
}

// FAT cannot rename over an existing file. Between unlink and rename the
// verified .tmp is the only copy. Fail closed even if it is from another robot.
Status current(const std::string& path, const backup_cipher::Key& key, std::string& json)
{
    const auto status = read_file(path, key, json);
    if (status != Status::Missing) return status;
    const auto tmp = path + ".tmp";
    const auto recovered = read_file(tmp, key, json);
    if (recovered == Status::Success && std::rename(tmp.c_str(), path.c_str()) != 0) {
        json.clear();
        return Status::Error;
    }
    return recovered;
}

}  // namespace

Status read(std::string& json)
{
    json.clear();
    const auto* key = hal_sd_backup::card_key();
    if (!key) return Status::Unavailable;
    Status status = Status::Unavailable;
    hal_bridge::board_sd_card_session([&](const char* mount) {
        status = current(std::string(mount) + kName, *key, json);
    });
    return status;
}

Status write(const std::string& json)
{
    if (json.empty() || json.size() > kMaxBytes) return Status::Error;
    const auto* key = hal_sd_backup::card_key();
    if (!key) return Status::Unavailable;
    Status status = Status::Unavailable;
    hal_bridge::board_sd_card_session([&](const char* mount) {
        const auto path = std::string(mount) + kName;
        std::string previous;
        // Check the mounted card every time, including after a hot swap. Never
        // replace an unreadable snapshot or one belonging to a different robot.
        status = current(path, *key, previous);
        if (status == Status::Error || previous == json) return;
        // A first save has no old snapshot to unlink. Its scratch file can
        // always be reused after a power cut, even mid-write. Never mistake
        // those incomplete bytes for the sole verified replacement above.
        const auto tmp = path + (status == Status::Missing ? ".part" : ".tmp");
        if (!stage(tmp, *key, json)) {
            std::remove(tmp.c_str());
            status = Status::Error;
            return;
        }
        if (status == Status::Success && std::remove(path.c_str()) != 0) {
            status = Status::Error;
            return;
        }
        status = std::rename(tmp.c_str(), path.c_str()) == 0 ? Status::Success : Status::Error;
    });
    return status;
}

}  // namespace reminder_store
