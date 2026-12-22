/* SPDX-License-Identifier: MIT */
#include "hal/backup_cipher.h"

#include <psa/crypto.h>
#include <cstdlib>

static void check(bool result)
{
    if (!result) std::abort();
}

int main()
{
    using namespace backup_cipher;
    check(psa_crypto_init() == PSA_SUCCESS);
    const Key key{};
    std::string plain, encoded, other;

    // AES-256-GCM known answer: zero key and IV, empty message and AAD.
    const std::string empty = "enc:v1:" + std::string(24, '0') + "530f8afbc74536b9a963b4f1c4cb738b";
    check(open(key, {}, empty, plain) && plain.empty());
    check(seal(key, {}, {}, encoded) && open(key, {}, encoded, plain) && plain.empty());

    const std::string aad("wifi\0test", 9);
    const std::string value("binary\0field\xff", 13);
    check(seal(key, aad, value, encoded) && seal(key, aad, value, other));
    check(encoded.substr(0, 7) == "enc:v1:" && encoded.size() == 63 + 2 * value.size());
    check(encoded.substr(7, 24) != other.substr(7, 24));
    check(open(key, aad, encoded, plain) && plain == value);
    check(!open(key, "wifi", encoded, plain) && plain.empty());
    Key wrong = key;
    wrong.back() = 1;
    check(!open(wrong, aad, encoded, plain) && plain.empty());

    auto reject = [&](std::string_view input) {
        plain = "stale";
        check(!open(key, aad, input, plain) && plain.empty());
    };
    reject({});
    reject(value);
    reject("enc:v1:");
    reject("enc:v2:" + encoded.substr(7));
    reject(encoded.substr(0, encoded.size() - 1));
    reject(encoded.substr(0, encoded.size() - 2));
    reject(encoded + "00");
    reject(encoded + '\0');
    reject("enc:v1:" + std::string(2 * (8193 + 28), '0'));
    for (size_t i = 7; i < encoded.size(); ++i) {
        other = encoded;
        other[i] = other[i] == '0' ? '1' : '0';
        reject(other);  // Changes in the nonce, ciphertext and tag must all fail.
        other[i] = 'g';
        reject(other);
    }
    // An alternative spelling of the same authenticated payload is invalid.
    other = empty;
    other[34] = 'F';
    check(!open(key, {}, other, plain) && plain.empty());

    const std::string limit(8192, 'x');
    check(seal(key, limit, limit, encoded));
    check(open(key, limit, encoded, plain) && plain == limit);
    check(!open(key, limit + 'x', encoded, plain) && plain.empty());
    check(!seal(key, aad, limit + 'x', encoded) && encoded.empty());
    check(!seal(key, limit + 'x', value, encoded) && encoded.empty());
}
