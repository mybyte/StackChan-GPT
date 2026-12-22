/* SPDX-License-Identifier: MIT */
#include "backup_key.h"

#include <bootloader_random.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <mbedtls/platform_util.h>
#include <psa/crypto.h>

#include <algorithm>
#include <cstddef>

namespace backup_key {
namespace {

constexpr auto kSubtype = static_cast<esp_partition_subtype_t>(0x40);
constexpr size_t kAddress = 0xF00000;
constexpr size_t kSectorSize = 0x1000;
constexpr std::array<uint8_t, 8> kMagic{'S', 'C', 'S', 'D', 'K', 'E', 'Y', '1'};
constexpr size_t kKeySize = backup_cipher::Key{}.size();
constexpr size_t kHashOffset = kMagic.size() + kKeySize;
constexpr size_t kHashSize = 32;

std::array<uint8_t, 12> nonce{};
bool nonce_ready = false;

struct BootEntropy {
    BootEntropy() { bootloader_random_enable(); }
    ~BootEntropy() { bootloader_random_disable(); }
};

struct Record {
    std::array<uint8_t, kHashOffset + kHashSize> bytes{};
    ~Record() { mbedtls_platform_zeroize(bytes.data(), bytes.size()); }

    uint8_t* key() { return bytes.data() + kMagic.size(); }
    uint8_t* hash() { return bytes.data() + kHashOffset; }

    bool generate()
    {
        std::copy(kMagic.begin(), kMagic.end(), bytes.begin());
        esp_fill_random(key(), kKeySize);
        size_t written = 0;
        return psa_hash_compute(PSA_ALG_SHA_256, bytes.data(), kHashOffset, hash(), kHashSize, &written) ==
                   PSA_SUCCESS && written == kHashSize;
    }

    bool valid()
    {
        return std::equal(kMagic.begin(), kMagic.end(), bytes.begin()) &&
               psa_hash_compare(PSA_ALG_SHA_256, bytes.data(), kHashOffset, hash(), kHashSize) == PSA_SUCCESS;
    }
};

bool erased(const uint8_t* data, size_t size)
{
    return std::all_of(data, data + size, [](uint8_t b) { return b == 0xff; });
}

bool erased_tail(const esp_partition_t* partition, size_t offset)
{
    // Keep the 4 KiB sector off the startup task's stack.
    uint8_t chunk[256];
    while (offset < kSectorSize) {
        const size_t size = std::min(sizeof(chunk), kSectorSize - offset);
        if (esp_partition_read(partition, offset, chunk, size) != ESP_OK || !erased(chunk, size)) {
            return false;
        }
        offset += size;
    }
    return true;
}

}  // namespace

bool load_or_create(backup_cipher::Key& out)
{
    nonce_ready = false;
    mbedtls_platform_zeroize(out.data(), out.size());
    const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, kSubtype, "backup_key");
    if (!partition || partition->address != kAddress || partition->size != kSectorSize || partition->encrypted) {
        return false;
    }

    Record record;
    auto& bytes = record.bytes;
    if (esp_partition_read(partition, 0, bytes.data(), bytes.size()) != ESP_OK ||
        !erased_tail(partition, bytes.size())) {
        return false;
    }

    BootEntropy entropy;
    if (psa_crypto_init() != PSA_SUCCESS) return false;
    if (erased(bytes.data(), bytes.size())) {
        Record fresh;
        if (!fresh.generate() ||
            esp_partition_write(partition, 0, fresh.bytes.data(), fresh.bytes.size()) != ESP_OK ||
            esp_partition_read(partition, 0, bytes.data(), bytes.size()) != ESP_OK || bytes != fresh.bytes) {
            return false;
        }
    }
    if (!record.valid()) return false;

    // Start at a fresh random 96-bit value each boot. Later backups can run
    // without an active radio and must not reconfigure a busy ADC for entropy.
    esp_fill_random(nonce.data(), nonce.size());
    nonce_ready = true;
    std::copy_n(record.key(), out.size(), out.begin());
    return true;
}

bool next_nonce(std::array<uint8_t, 12>& out)
{
    if (!nonce_ready) return false;
    out = nonce;
    for (auto it = nonce.rbegin(); it != nonce.rend(); ++it) {
        if (++*it != 0) return true;
    }
    nonce_ready = false;  // Never wrap around.
    return true;
}

}  // namespace backup_key
