/* SPDX-License-Identifier: MIT */
#include "hal/backup_store.h"
#include "hal/prompt_store.h"
#include <psa/crypto.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using namespace hal_sd_backup;

static void check(bool passed)
{
    if (!passed) std::abort();
}

static std::string read(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    check(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

static void write(const fs::path& path, const std::string& data)
{
    std::ofstream out(path, std::ios::binary);
    out << data;
    check(out.good());
}

int main()
{
    check(psa_crypto_init() == PSA_SUCCESS);
    backup_cipher::Key key{}, other{};
    check(psa_generate_random(key.data(), key.size()) == PSA_SUCCESS);
    const auto dir = fs::temp_directory_path() /
        ("stackchan-card-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(dir));
    const auto mount = dir.string();
    const auto config = dir / "stackchan_config.json";
    const auto tmp = dir / "stackchan_config.json.tmp";
    const auto old = dir / "openai_key.txt";
    const auto alt = dir / "api_key.txt";
    auto load = [&](Backup_t& out) { return read_card(mount.c_str(), key, out); };
    auto save = [&](const Backup_t& snapshot) { return save_card(mount.c_str(), key, snapshot); };

    Backup_t backup, result;
    check(load(backup) == CardStatus::Empty);
    check(save(backup) == CardStatus::Empty && fs::is_empty(dir));
    write(config, R"({"version":1,"wifi":[{"ssid":"station","password":"fixture-password"}],
                     "openai":{"api_key":"fixture-token","chat_model":"model-a"}})");
    write(old, "fixture-token\n");
    write(alt, "separate-fixture");
    check(load(backup) == CardStatus::PlaintextRemaining);
    check(backup.wifi.size() == 1 && backup.wifi.front().password == "fixture-password");
    check(backup.openai.apiKey == "fixture-token");
    check(!fs::exists(old) && read(alt) == "separate-fixture");
    const auto encrypted = read(config);
    check(encrypted.find("fixture") == std::string::npos && encrypted.find("model-a") != std::string::npos);
    check(decode(encrypted, key, result) == Format::Encrypted && same_settings(result, backup));
    fs::remove(alt);
    check(save(backup) == CardStatus::Ready && read(config) == encrypted);
    check(save(Backup_t{}) == CardStatus::Empty && read(config) == encrypted);

    // A wrong key, untrusted text fallback, malformed file or late card must
    // never turn a failed restore into destructive auto-save.
    write(old, "bad-fallback");
    check(read_card(mount.c_str(), other, result) == CardStatus::Error);
    check(same_settings(result, Backup_t{}));
    check(save_card(mount.c_str(), other, backup) == CardStatus::Error);
    check(read(config) == encrypted && read(old) == "bad-fallback");
    fs::remove(old);
    Backup_t partial;
    partial.identity = std::make_unique<admin::Identity>();
    check(partial.identity->generate({192, 0, 2, 2}));
    check(save(partial) == CardStatus::Error && read(config) == encrypted);

    fs::rename(config, tmp);
    check(read_card(mount.c_str(), other, result) == CardStatus::Error && read(tmp) == encrypted);
    check(load(result) == CardStatus::Ready && same_settings(result, backup));
    check(read(config) == encrypted && !fs::exists(tmp));
    backup.identity = std::move(partial.identity);
    check(save(backup) == CardStatus::Ready && load(result) == CardStatus::Ready);
    check(same_settings(backup, result) && !fs::exists(tmp));
    backup.openai.chatModel = "model-b";
    check(save(backup) == CardStatus::Ready && load(result) == CardStatus::Ready);
    check(same_settings(backup, result));

    for (const auto& invalid : {encrypted.substr(0, encrypted.size() / 2), std::string(65537, 'x')}) {
        write(config, invalid);
        check(load(result) == CardStatus::Error && save(backup) == CardStatus::Error);
        check(read(config) == invalid);
    }
    fs::remove(config);
    write(alt, "  \"text-fixture\" \n");
    check(save(backup) == CardStatus::Error && !fs::exists(config));
    check(load(result) == CardStatus::Ready && result.openai.apiKey == "text-fixture");
    check(!fs::exists(alt) && read(config).find("text-fixture") == std::string::npos);
    check(load(result) == CardStatus::Ready && result.openai.apiKey == "text-fixture");
    fs::remove(config);

    // A background save must not drop an old JSON-only prompt before migration.
    write(config, R"({"version":1,"wifi":[],"openai":{"sys_prompt":"old prompt","chat_model":"test"}})");
    check(load(result) == CardStatus::Ready && result.openai.legacySystemPrompt == "old prompt");
    const auto legacy = read(config);
    Backup_t snapshot;
    snapshot.openai.chatModel = "test";
    check(save(snapshot) == CardStatus::Error && read(config) == legacy);
    check(prompt_store::migrate(mount.c_str(), result.openai.legacySystemPrompt));
    check(save(snapshot) == CardStatus::Ready && read(config).find("sys_prompt") == std::string::npos);
    check(load(result) == CardStatus::Ready && result.openai.legacySystemPrompt.empty());
    const auto prompt = dir / "system_prompt.txt";
    check(read(prompt) == "old prompt");
    const std::string large(130 * 1024, 'x');
    write(prompt, large);
    snapshot.openai.chatModel = "new";
    check(save(snapshot) == CardStatus::Ready && read(prompt) == large);
    check(read(config).find("sys_prompt") == std::string::npos);
    fs::remove(prompt);
    fs::remove(config);
    fs::remove(dir);
}
