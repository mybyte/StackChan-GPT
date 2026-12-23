// SPDX-License-Identifier: MIT
#include "local_wake_store.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace local_wake {
namespace {

constexpr const char* kCurrent = "/wake.bin";
constexpr const char* kPrevious = "/scwake.bak";
constexpr const char* kStaging = "/scwake.tmp";

bool matches_file(const std::string& path, const uint8_t* image)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    uint8_t block[512];
    bool match = true;
    for (size_t offset = 0; offset < Detector::kFileSize; offset += sizeof(block)) {
        const size_t count = std::min(sizeof(block), Detector::kFileSize - offset);
        if (std::fread(block, 1, count, file) != count || std::memcmp(image + offset, block, count)) {
            match = false;
            break;
        }
    }
    match = match && std::fgetc(file) == EOF && !std::ferror(file);
    return std::fclose(file) == 0 && match;
}

bool stage(const std::string& path, const uint8_t* image)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    bool ok = std::fwrite(image, 1, Detector::kFileSize, file) == Detector::kFileSize &&
              std::fflush(file) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(file)) == 0;
#else
    ok = ok && fsync(fileno(file)) == 0;
#endif
    return std::fclose(file) == 0 && ok && matches_file(path, image);
}

}  // namespace

CardModel read_model(const char* mount, Detector& candidate)
{
    const std::string root(mount), current = root + kCurrent, previous = root + kPrevious;
    FILE* file = std::fopen(current.c_str(), "rb");
    const bool recovering = !file && errno == ENOENT;
    if (recovering) file = std::fopen(previous.c_str(), "rb");
    if (!file) return errno == ENOENT ? CardModel::Missing : CardModel::Error;
    const bool valid = candidate.load(file);
    if (std::fclose(file) != 0 || !valid) return CardModel::Error;
    // Power may have been lost between the two FAT renames. The old model
    // remains usable even on a card that has since become read-only.
    if (recovering) std::rename(previous.c_str(), current.c_str());
    return CardModel::Loaded;
}

bool save_model(const char* mount, const Detector& candidate)
{
    if (!candidate.image()) return false;
    const std::string root(mount), current = root + kCurrent, previous = root + kPrevious;
    const std::string staging = root + kStaging;
    struct stat info {};
    const bool replacing = stat(current.c_str(), &info) == 0;
    if (replacing ? !S_ISREG(info.st_mode) : errno != ENOENT) return false;
    if (!stage(staging, candidate.image())) {
        unlink(staging.c_str());
        return false;
    }

    // FAT cannot rename over an existing file. Never discard the last
    // committed model before the candidate has been flushed and read back.
    if (replacing && ((unlink(previous.c_str()) != 0 && errno != ENOENT) ||
                      std::rename(current.c_str(), previous.c_str()) != 0)) {
        unlink(staging.c_str());
        return false;
    }
    if (std::rename(staging.c_str(), current.c_str()) != 0) {
        if (replacing) std::rename(previous.c_str(), current.c_str());
        unlink(staging.c_str());
        return false;
    }
    unlink(previous.c_str());
    return true;
}

}  // namespace local_wake
