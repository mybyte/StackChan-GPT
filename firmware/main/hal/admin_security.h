/* SPDX-License-Identifier: MIT */
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace admin {

// Fixed layouts for versioned NVS blobs. DER is written at the end of each buffer.
struct Identity {
    uint16_t cert_len = 0;
    uint16_t key_len = 0;
    uint8_t cert[640]{};
    uint8_t key[160]{};

    ~Identity();
    const uint8_t* certificate() const { return cert + sizeof(cert) - cert_len; }
    const uint8_t* private_key() const { return key + sizeof(key) - key_len; }
    bool generate(std::array<uint8_t, 4> ipv4);
    bool validate(std::string& fingerprint) const;
};

struct Password {
    uint32_t iterations;
    uint8_t salt[16];
    uint8_t verifier[32];

    bool make(std::string_view password);
    bool matches(std::string_view password) const;
    bool valid() const;
};

class Session {
public:
    bool issue(int64_t now);
    void clear();
    bool accepts(std::string_view cookie, int64_t now) const;
    const char* token() const { return token_; }

private:
    char token_[65]{};
    int64_t expires_ = 0;
};

class Attempts {
public:
    bool blocked(int64_t now) const { return now < blocked_until_; }
    void failed(int64_t now);
    void reset() { *this = {}; }

private:
    int failures_ = 0;
    int64_t blocked_until_ = 0;
};

}  // namespace admin
