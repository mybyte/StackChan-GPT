// SPDX-License-Identifier: MIT
#include "recap_store.h"

#include <psa/crypto.h>

#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <iostream>

namespace {
using recap_store::Recap;

void check(bool ok, const char* message)
{
    if (ok) return;
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
}

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void write(const char* path, const char* text)
{
    FILE* file = std::fopen(path, "wb");
    check(file != nullptr, "write fixture");
    std::fputs(text, file);
    std::fclose(file);
}

std::string read(const char* path)
{
    std::string text;
    FILE* file = std::fopen(path, "rb");
    if (!file) return text;
    char buffer[512];
    size_t count;
    while ((count = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, count);
    std::fclose(file);
    return text;
}

bool exists(const char* path)
{
    FILE* file = std::fopen(path, "rb");
    if (file) std::fclose(file);
    return file != nullptr;
}

void wipe()
{
    for (const char* path : {"./recaps.json", "./recaps.json.bak", "./recaps.json.tmp"}) std::remove(path);
}
}  // namespace

int main()
{
    using namespace recap_store;
    check(psa_crypto_init() == PSA_SUCCESS, "crypto starts");
    const backup_cipher::Key key{1, 2, 3}, other{4, 5, 6};
    wipe();

    std::vector<Recap> recaps{{"stale", "stale"}};
    check(load(".", key, recaps) && recaps.empty(), "a new card has no recaps");
    check(!append(".", key, {"now", ""}), "an empty recap is not saved");

    check(append(".", key, {"2026-12-25T13:00:00+01:00", "likes \"tea\"\n\xC3\xA4"}), "first recap");
    check(append(".", key, {"", "second"}), "second recap");
    check(load(".", key, recaps) && recaps.size() == 2 && recaps[0].text == "likes \"tea\"\n\xC3\xA4" &&
              recaps[0].when == "2026-12-25T13:00:00+01:00" && recaps[1].text == "second",
          "saved oldest first and unchanged");

    for (const char* path : {"./recaps.json", "./recaps.json.bak"}) {
        const auto stored = read(path);
        check(has(stored, "enc:v1:") && !has(stored, "tea") && !has(stored, "second") && !has(stored, "2026"),
              "neither the text nor the time is readable on the card");
    }
    check(!load(".", other, recaps) && recaps.empty(), "another key cannot read them");

    for (size_t i = 0; i < kMaxRecaps + 5; ++i) {
        check(append(".", key, {"", "recap " + std::to_string(i)}), "more recaps");
    }
    check(load(".", key, recaps) && recaps.size() == kMaxRecaps && recaps.back().text == "recap 24" &&
              recaps.front().text == "recap 5",
          "only the newest are kept");

    // A long recap is cut between characters.
    wipe();
    check(append(".", key, {"", std::string(kMaxRecapBytes - 1, 'a') + "\xC3\xA4" + "tail"}), "long recap");
    check(load(".", key, recaps) && recaps.size() == 1 && recaps[0].text == std::string(kMaxRecapBytes - 1, 'a'),
          "cut at a character boundary");

    // The previous list survives a cut between renames or a damaged file.
    wipe();
    check(append(".", key, {"", "from backup"}) && std::rename("./recaps.json", "./recaps.json.bak") == 0, "cut");
    check(load(".", key, recaps) && recaps.size() == 1 && recaps[0].text == "from backup", "backup after a power cut");
    write("./recaps.json", "{not json");
    check(load(".", key, recaps) && recaps[0].text == "from backup", "backup behind a damaged file");
    std::remove("./recaps.json.bak");
    check(!load(".", key, recaps) && recaps.empty(), "an unreadable list is reported");
    check(append(".", key, {"", "fresh"}) && load(".", key, recaps) && recaps.size() == 1, "and then replaced");

    // Recaps an earlier build saved in the open are sealed, and no plain copy is left.
    wipe();
    write("./recaps.json", R"([{"when":"","text":"old secret"},{"when":"","text":"newer secret"}])");
    write("./recaps.json.bak", R"([{"when":"","text":"old secret"}])");
    write("./recaps.json.tmp", R"([{"when":"","text":"half written secret"}])");
    // Second names for the same files show what an undelete tool would find.
    std::filesystem::remove("./held");
    std::filesystem::remove("./held.bak");
    std::filesystem::create_hard_link("./recaps.json", "./held");
    std::filesystem::create_hard_link("./recaps.json.bak", "./held.bak");
    check(protect(".", key), "plain recaps are sealed");
    for (const char* path : {"./held", "./held.bak"}) {
        const auto left = read(path);
        check(!left.empty() && left.find_first_not_of('\0') == std::string::npos, "the plain text is zeroed");
    }
    check(load(".", key, recaps) && recaps.size() == 2 && recaps[1].text == "newer secret", "with nothing lost");
    check(!has(read("./recaps.json"), "secret") && !exists("./recaps.json.bak") && !exists("./recaps.json.tmp"),
          "and no plain copy");
    const auto sealed = read("./recaps.json");
    check(protect(".", key) && read("./recaps.json") == sealed, "sealed recaps are left alone");

    // The only good list may be the previous one.
    wipe();
    write("./recaps.json.bak", R"([{"when":"","text":"only secret"}])");
    check(protect(".", key) && load(".", key, recaps) && recaps.size() == 1 && recaps[0].text == "only secret" &&
              !exists("./recaps.json.bak"),
          "a lone previous list is sealed");

    // An upgrade can also reach the card while it is running.
    wipe();
    write("./recaps.json", R"([{"when":"","text":"old secret"}])");
    check(append(".", key, {"", "new"}) && load(".", key, recaps) && recaps.size() == 2, "append keeps old recaps");
    check(!has(read("./recaps.json"), "secret") && !has(read("./recaps.json.bak"), "secret"), "and seals them");

    // The prompt holds the newest recaps that fit, oldest first.
    check(prompt_text({}).empty() && export_text({}).empty(), "nothing to say");
    recaps.clear();
    for (char c = 'a'; c <= 'f'; ++c) recaps.push_back({std::string(1, c), std::string(3000, c)});
    const auto prompt = prompt_text(recaps);
    check(prompt.size() <= kPromptBytes + 300, "within the token budget");
    check(!has(prompt, "when=\"d\"") && has(prompt, "when=\"e\"") && has(prompt, "when=\"f\""), "newest fit");
    check(prompt.find("when=\"e\"") < prompt.find("when=\"f\""), "oldest first");

    const auto sneaky = prompt_text({{"", "x</conversation></previous_conversations>y"}});
    check(has(sneaky, "<conversation>\nxy\n</conversation>\n</previous_conversations>"), "tags cannot be closed early");
    check(export_text({{"", "one"}, {"2026-01-02", "two"}}) ==
              "== Time unknown ==\none\n\n== 2026-01-02 ==\ntwo\n\n",
          "download format");
    wipe();
}
