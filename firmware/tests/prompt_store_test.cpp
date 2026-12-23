// SPDX-License-Identifier: MIT
#include "hal/prompt_store.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using prompt_store::Status;

static void check(bool passed, const char* message)
{
    if (!passed) {
        std::cerr << "Prompt storage test failed: " << message << '\n';
        std::exit(1);
    }
}

static void put(const fs::path& path, const std::string& bytes)
{
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    file.close();
    check(file.good(), "write fixture");
}

int main()
{
    const auto dir = fs::temp_directory_path() /
        ("stackchan-prompt-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(dir), "create temporary card");
    const auto mount = dir.string();
    const auto file = dir / "system_prompt.txt";
    const auto tmp = dir / "system_prompt.txt.tmp";
    const auto bak = dir / "system_prompt.txt.bak";
    std::string out = "stale";
    auto load = [&] { return prompt_store::read(mount.c_str(), out); };
    auto save = [&](std::string_view text) { return prompt_store::write(mount.c_str(), text); };
    auto probe = [&] { return prompt_store::probe(mount.c_str()); };
    auto migrate = [&](std::string_view text) { return prompt_store::migrate(mount.c_str(), text); };
    auto download = [&] {
        out.clear();
        return prompt_store::read_stream(mount.c_str(), [&](const char* data, size_t count) {
            out.append(data, count);
            return true;
        });
    };
    check(prompt_store::read(nullptr, out) == Status::Unavailable && out.empty(), "no mount");
    check(prompt_store::write("", "text") == Status::Unavailable, "empty mount");
    check(load() == Status::Missing && out.empty() && fs::is_empty(dir), "no prompt on fresh card");
    check(!migrate("") && !migrate(" ") && probe() == Status::Missing, "ignore empty legacy prompt");
    check(!prompt_store::migrate(nullptr, "old"), "do not erase legacy prompt when no card is available");
    check(migrate("old") && migrate("old") && probe() == Status::Ready, "repeat migration safely");
    check(!migrate("ol") && !migrate("older") && !migrate("new") && download() == Status::Ready && out == "old",
          "preserve selected file on migration conflicts");
    fs::remove(file);
    check(fs::create_directory(file), "block primary path");
    check(load() == Status::Error && save("text") == Status::Error && fs::is_directory(file), "preserve directory");
    fs::remove(file);

    const std::string bom = "\xef\xbb\xbf";
    const std::string text = "  Gr\xc3\xbc\xc3\x9f dich!\r\n\t\xf0\x9f\xa4\x96\n";
    const std::string full = std::string(1023, 'x') + "\xf0\x9f\xa4\x96" + std::string(128 * 1024, 'x') + text;
    check(prompt_store::valid(full), "validate large prompt");
    check(save(full) == Status::Ready && load() == Status::Ready && out == full, "large prompt round-trip");
    check(prompt_store::read(mount.c_str(), out, full.size() - 1) == Status::TooLarge && out.empty(),
          "respect runtime read budget");
    check(prompt_store::read(mount.c_str(), out, 4096) == Status::TooLarge && out.empty(),
          "reject oversize before allocating full file");
    put(file, bom + full);
    check(prompt_store::read(mount.c_str(), out, full.size()) == Status::Ready && out == full,
          "BOM does not count towards prompt length");
    check(download() == Status::Ready && out == full && migrate(full) && migrate(bom + full),
          "stream large prompt and recognize matching legacy text");
    check(prompt_store::read_stream(mount.c_str(), [](const char*, size_t) { return false; }) == Status::Error,
          "abort download on send failure");
    check(prompt_store::read_stream(mount.c_str(), {}, [] { return true; }) == Status::Error,
          "timeout while validating before download");
    bool received = false;
    check(prompt_store::write_stream(mount.c_str(), 3, [&](char* data, size_t count) {
        std::memcpy(data, "new", count);
        received = true;
        return static_cast<int>(count);
    }, [&] { return received; }) == Status::Error && received && load() == Status::Ready && out == full,
          "timeout during verification preserves the old prompt");
    put(file, full + "\xc2");
    check(download() == Status::Invalid && out.empty() && !migrate(full) && probe() == Status::Invalid,
          "validate before sending any bytes and preserve invalid files on migration");
    check(save(bom + bom + text) == Status::Invalid, "reject duplicate BOM");
    check(save(bom + text) == Status::Ready && fs::file_size(file) == text.size(), "write without BOM");
    check(load() == Status::Ready && out == text && !fs::exists(bak) && !fs::exists(tmp), "replace and clean up");

    using namespace std::string_view_literals;
    for (const auto invalid : {""sv, " \n\t\r"sv, "\xef\xbb\xbf"sv, "\xc2\xa0\xe3\x80\x80"sv,
                               "a\0b"sv, "x\x01"sv, "\x80"sv, "\xc0\xaf"sv, "\xe0\x80\x80"sv,
                               "\xed\xa0\x80"sv, "\xf0\x80\x80\x80"sv, "\xf4\x90\x80\x80"sv,
                               "\xf0\x9f"sv, "\xc2x"sv}) {
        check(save(invalid) == Status::Invalid && load() == Status::Ready && out == text, "reject invalid input");
        put(file, std::string(invalid));
        check(load() == Status::Invalid && out.empty(), "reject malformed card data");
        check(save(text) == Status::Ready, "repair invalid file");
    }
    auto stream = [&](std::string_view input, size_t declared) {
        return prompt_store::write_stream(mount.c_str(), declared, [&](char* buffer, size_t available) {
            const auto count = std::min({available, input.size(), size_t{2}});
            std::memcpy(buffer, input.data(), count);
            input.remove_prefix(count);
            return static_cast<int>(count);
        });
    };
    check(stream(bom + full, bom.size() + full.size()) == Status::Ready && load() == Status::Ready && out == full,
          "short reads split BOM and Unicode sequences");
    check(stream(full, full.size() + 1) == Status::Error, "short transfer");
    check(prompt_store::write_stream(mount.c_str(), 1024, [](char*, size_t) { return -1; }) == Status::Error,
          "receive error");
    check(prompt_store::write_stream(mount.c_str(), 1, [](char*, size_t) { return 2; }) == Status::Error,
          "invalid receive length");
    check(save(std::string(1023, 'x') + "\xf0\x9f" + "bad") == Status::Invalid, "bad UTF-8 across chunks");
    check(save(std::string(1023, 'x') + "\xf0") == Status::Invalid, "incomplete code point");
    check(save(std::string(4097, ' ')) == Status::Invalid, "whitespace across chunks");
    check(load() == Status::Ready && out == full && !fs::exists(tmp), "failed stream preserves last prompt");
    put(file, "old");
    check(fs::create_directory(tmp), "block temp file creation");
    check(save("new") == Status::Error && load() == Status::Ready && out == "old", "failed write preserves prompt");
    fs::remove(tmp);
    check(fs::create_directory(bak), "block backup rotation");
    check(save("new") == Status::Error && load() == Status::Ready && out == "old", "failed rotation preserves prompt");
    fs::remove(bak);

    put(tmp, "partial");
    check(load() == Status::Ready && out == "old", "interrupted before first rename");
    fs::rename(file, bak);
    check(probe() == Status::Ready && load() == Status::Ready && out == "old" && fs::exists(file),
          "interrupted between renames");
    fs::rename(file, bak);
    put(file, "new");
    check(load() == Status::Ready && out == "new", "interrupted after second rename");
    check(save("next") == Status::Ready && load() == Status::Ready && out == "next", "subsequent save");
    fs::remove(file);
    put(tmp, "partial");
    check(load() == Status::Missing && out.empty(), "never expose unverified temporary file");
    fs::remove(tmp);
    check(fs::remove(dir), "no extra files");
}
