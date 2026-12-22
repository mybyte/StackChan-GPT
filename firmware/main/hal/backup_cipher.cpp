/* SPDX-License-Identifier: MIT */
#include "backup_cipher.h"
#ifdef ESP_PLATFORM
#include "backup_key.h"
#endif

#include <mbedtls/platform_util.h>
#include <psa/crypto.h>
#include <algorithm>
#include <vector>

namespace backup_cipher {
namespace {

// v1 stores nonce || ciphertext || tag in lowercase hex after the prefix.
constexpr std::string_view kPrefix = "enc:v1:";
constexpr size_t kNonce = 12;
constexpr size_t kTag = 16;
constexpr size_t kMaxField = 8192;

bool next_nonce(std::array<uint8_t, kNonce>& nonce)
{
#ifdef ESP_PLATFORM
    return backup_key::next_nonce(nonce);
#else
    return psa_generate_random(nonce.data(), nonce.size()) == PSA_SUCCESS;
#endif
}

const uint8_t* bytes(std::string_view value)
{
    return reinterpret_cast<const uint8_t*>(value.data());
}

bool import_key(const Key& key, psa_key_usage_t usage, psa_key_id_t& id)
{
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attrs, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attrs, 256);
    psa_set_key_algorithm(&attrs, PSA_ALG_GCM);
    psa_set_key_usage_flags(&attrs, usage);
    const auto status = psa_import_key(&attrs, key.data(), key.size(), &id);
    psa_reset_key_attributes(&attrs);
    return status == PSA_SUCCESS;
}

int digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool decode(std::string_view encoded, std::vector<uint8_t>& raw)
{
    if (encoded.substr(0, kPrefix.size()) != kPrefix) return false;
    encoded.remove_prefix(kPrefix.size());
    if (encoded.size() % 2 || encoded.size() < 2 * (kNonce + kTag) ||
        encoded.size() > 2 * (kNonce + kTag + kMaxField)) return false;

    raw.resize(encoded.size() / 2);
    for (size_t i = 0; i < raw.size(); ++i) {
        const int hi = digit(encoded[2 * i]);
        const int lo = digit(encoded[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        raw[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

}  // namespace

bool seal(const Key& key, std::string_view aad, std::string_view plain, std::string& encoded)
{
    if (plain.size() > kMaxField || aad.size() > kMaxField) {
        encoded.clear();
        return false;
    }
    std::array<uint8_t, kNonce> nonce;
    std::vector<uint8_t> raw(kNonce + plain.size() + kTag);
    psa_key_id_t id = 0;
    if (!next_nonce(nonce) || !import_key(key, PSA_KEY_USAGE_ENCRYPT, id)) {
        encoded.clear();
        return false;
    }
    std::copy(nonce.begin(), nonce.end(), raw.begin());
    size_t written = 0;
    const auto status = psa_aead_encrypt(id, PSA_ALG_GCM, raw.data(), kNonce, bytes(aad), aad.size(),
                                         bytes(plain), plain.size(), raw.data() + kNonce, raw.size() - kNonce, &written);
    if (psa_destroy_key(id) != PSA_SUCCESS || status != PSA_SUCCESS || written != raw.size() - kNonce) {
        encoded.clear();
        return false;
    }

    constexpr char digits[] = "0123456789abcdef";
    encoded.assign(kPrefix);
    encoded.reserve(kPrefix.size() + 2 * raw.size());
    for (const uint8_t byte : raw) {
        encoded.push_back(digits[byte >> 4]);
        encoded.push_back(digits[byte & 15]);
    }
    return true;
}

bool open(const Key& key, std::string_view aad, std::string_view encoded, std::string& plain)
{
    std::vector<uint8_t> raw;
    psa_key_id_t id = 0;
    if (aad.size() > kMaxField || !decode(encoded, raw) || !import_key(key, PSA_KEY_USAGE_DECRYPT, id)) {
        plain.clear();
        return false;
    }

    // Keep unauthenticated data private until PSA has verified the entire tag.
    const size_t size = raw.size() - kNonce - kTag;
    std::vector<uint8_t> tmp(size ? size : 1);
    size_t written = 0;
    const auto status = psa_aead_decrypt(id, PSA_ALG_GCM, raw.data(), kNonce, bytes(aad), aad.size(),
                                         raw.data() + kNonce, raw.size() - kNonce, tmp.data(), tmp.size(), &written);
    const bool ok = psa_destroy_key(id) == PSA_SUCCESS && status == PSA_SUCCESS && written == size;
    if (ok) plain.assign(reinterpret_cast<const char*>(tmp.data()), written);
    else plain.clear();
    mbedtls_platform_zeroize(tmp.data(), tmp.size());
    return ok;
}

}  // namespace backup_cipher
