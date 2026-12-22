/* SPDX-License-Identifier: MIT */
#include "hal/backup_key.h"

#include <bootloader_random.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <psa/crypto.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
void check(bool ok)
{
    if (!ok) std::abort();
}

esp_partition_t partition{0xF00000, 0x1000, false};
std::array<uint8_t, 0x1000> sector;
std::array<uint8_t, 12> seed{};
bool found = true, entropy = false;
int writes = 0, key_draws = 0;
enum class Fault { None, Read, Write, CorruptWrite };
Fault fault = Fault::None;
}  // namespace

void bootloader_random_enable()
{
    check(!entropy);
    entropy = true;
}

void bootloader_random_disable()
{
    check(entropy);
    entropy = false;
}

void esp_fill_random(void* buffer, size_t size)
{
    check(entropy);
    if (size == seed.size()) {
        std::memcpy(buffer, seed.data(), size);
    } else {
        check(size == 32);
        ++key_draws;
        for (size_t i = 0; i < size; ++i) static_cast<uint8_t*>(buffer)[i] = static_cast<uint8_t>(i);
    }
}

const esp_partition_t* esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                 const char* label)
{
    check(type == ESP_PARTITION_TYPE_DATA && subtype == 0x40 && std::strcmp(label, "backup_key") == 0);
    return found ? &partition : nullptr;
}

int esp_partition_read(const esp_partition_t* part, size_t offset, void* dst, size_t size)
{
    check(part == &partition && offset + size <= sector.size());
    if (fault == Fault::Read) return -1;
    std::memcpy(dst, sector.data() + offset, size);
    return ESP_OK;
}

int esp_partition_write(const esp_partition_t* part, size_t offset, const void* src, size_t size)
{
    check(part == &partition && offset == 0 && size == 72);
    check(std::all_of(sector.begin(), sector.end(), [](uint8_t b) { return b == 0xff; }));
    ++writes;
    if (fault == Fault::Write) return -1;
    std::memcpy(sector.data(), src, size);
    if (fault == Fault::CorruptWrite) sector[8] ^= 1;
    return ESP_OK;
}

int main()
{
    using namespace backup_key;
    backup_cipher::Key key{};
    std::array<uint8_t, 12> nonce{};
    check(!next_nonce(nonce));
    auto reject = [&] {
        key.fill(1);
        check(!load_or_create(key) && key == backup_cipher::Key{});
        check(!entropy && !next_nonce(nonce));
    };

    sector.fill(0xff);
    found = false;
    reject();
    found = true;
    partition.address += 0x1000;
    reject();
    partition.address -= 0x1000;
    sector.back() = 0;  // Blank header, but the rest of the sector is in use.
    reject();
    sector.back() = 0xff;
    fault = Fault::Read;
    reject();
    check(writes == 0 && key_draws == 0);

    fault = Fault::Write;
    reject();
    fault = Fault::CorruptWrite;
    reject();
    fault = Fault::None;
    reject();  // A damaged record must never trigger automatic re-keying.
    check(writes == 2);

    sector.fill(0xff);
    seed.back() = 0xff;
    check(load_or_create(key) && !entropy && writes == 3 && key_draws == 3);
    check(std::memcmp(sector.data(), "SCSDKEY1", 8) == 0);
    check(std::equal(key.begin(), key.end(), sector.begin() + 8));
    check(psa_hash_compare(PSA_ALG_SHA_256, sector.data(), 40, sector.data() + 40, 32) == PSA_SUCCESS);
    check(next_nonce(nonce) && nonce == seed);
    check(next_nonce(nonce) && nonce[10] == 1 && nonce[11] == 0);

    const auto original = key;
    seed.fill(0xff);
    check(load_or_create(key) && key == original && !entropy);
    check(next_nonce(nonce) && nonce == seed && !next_nonce(nonce));
    for (size_t i = 0; i < 72; ++i) {
        sector[i] ^= 1;
        reject();
        sector[i] ^= 1;
    }
    check(writes == 3 && key_draws == 3);
}
