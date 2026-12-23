// SPDX-License-Identifier: MIT
#include "hal/board/sd_card.h"
#include "hal/local_wake_store.h"
#include "hal/prompt_store.h"
#include <esp_heap_caps.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;
using local_wake::Detector;
using local_wake::Upload;

namespace {

bool mounted = false;
int sessions = 0;
const auto card = fs::temp_directory_path() /
    ("stackchan-wake-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

void check(bool condition)
{
    if (!condition) throw std::runtime_error("Wake upload check failed");
}

std::vector<uint8_t> model(const char* phrase)
{
    std::vector<uint8_t> data(Detector::kFileSize);
    std::memcpy(data.data(), "SCWAKE01", 8);
    std::memcpy(data.data() + 8, phrase, std::strlen(phrase));
    const float threshold = 0.6f;
    std::memcpy(data.data() + 72, &threshold, sizeof(threshold));
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < data.size() - 4; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320u : 0u);
    }
    crc = ~crc;
    std::memcpy(data.data() + data.size() - 4, &crc, 4);
    return data;
}

Upload send_model(const std::vector<uint8_t>& data)
{
    struct Stream {
        const std::vector<uint8_t>& bytes;
        size_t used;
    } stream{data, 0};
    return local_wake::upload(&stream, [](void* context, char* buffer, size_t capacity) -> int {
        auto& stream = *static_cast<Stream*>(context);
        const auto count = std::min({stream.bytes.size() - stream.used, capacity, size_t{373}});
        if (!count) return -1;
        std::memcpy(buffer, stream.bytes.data() + stream.used, count);
        stream.used += count;
        return static_cast<int>(count);
    });
}

void verify(const std::string& phrase, const std::vector<uint8_t>& expected)
{
    check(local_wake::active() && local_wake::status() == phrase);
    Detector rebooted;
    check(local_wake::read_model(card.string().c_str(), rebooted) == local_wake::CardModel::Loaded);
    check(rebooted.phrase() == phrase);
    check(std::memcmp(rebooted.image(), expected.data(), expected.size()) == 0);
}

}  // namespace

bool hal_bridge::board_sd_card_session(const std::function<void(const char*)>& fn)
{
    ++sessions;
    if (mounted) fn(card.string().c_str());
    return mounted;
}

int main()
{
    check(fs::create_directory(card));
    local_wake::load_from_card(card.string().c_str());
    check(!local_wake::active());
    const auto first = model("Hey Bender");
    const auto second = model("Hey Wanze");
    auto invalid = second;
    invalid[300] ^= 0x40;
    Detector embedded;
    check(embedded.load_image(first.data(), first.size()) && std::string(embedded.phrase()) == "Hey Bender");
    check(!embedded.load_image(invalid.data(), invalid.size()) && !embedded.image());
    check(!embedded.load_image(first.data(), first.size() - 1) && !embedded.image());
    auto interrupted = second;
    interrupted.resize(4242);
    fail_allocation = true;
    check(send_model(first) == Upload::NoMemory);
    fail_allocation = false;
    check(send_model(interrupted) == Upload::Incomplete);
    check(send_model(invalid) == Upload::Invalid);
    check(sessions == 0);
    check(send_model(first) == Upload::NoCard);
    check(!local_wake::active());

    mounted = true;
    const std::string long_prompt(132 * 1024, 'x');
    check(prompt_store::write(card.string().c_str(), long_prompt) == prompt_store::Status::Ready);
    check(send_model(first) == Upload::Activated);
    verify("Hey Bender", first);
    check(send_model(invalid) == Upload::Invalid);
    check(send_model(interrupted) == Upload::Incomplete);
    check(sessions == 2);
    // Simulate a card on which staging or renaming the old file fails.
    for (const char* path : {"scwake.tmp", "scwake.bak"}) {
        check(fs::create_directory(card / path));
        check(send_model(second) == Upload::WriteError);
        verify("Hey Bender", first);
        check(fs::remove(card / path));
    }
    check(send_model(second) == Upload::Activated);
    verify("Hey Wanze", second);
    check(!fs::exists(card / "scwake.tmp") && !fs::exists(card / "scwake.bak"));
    // Simulate loss of power after the first rename. Ignore an uncommitted candidate.
    fs::rename(card / "wake.bin", card / "scwake.bak");
    std::ofstream(card / "scwake.tmp") << "partial";
    verify("Hey Wanze", second);
    check(fs::exists(card / "wake.bin"));
    check(send_model(first) == Upload::Activated);
    verify("Hey Bender", first);
    std::string prompt;
    check(prompt_store::read(card.string().c_str(), prompt) == prompt_store::Status::Ready && prompt == long_prompt);
    check(prompt_store::write(card.string().c_str(), "new prompt") == prompt_store::Status::Ready);
    verify("Hey Bender", first);
    fs::remove(card / "system_prompt.txt");
    fs::remove(card / "wake.bin");
    check(fs::remove(card));
}
