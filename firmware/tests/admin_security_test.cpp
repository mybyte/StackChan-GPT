/* SPDX-License-Identifier: MIT */
#include "hal/admin_security.h"
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#include <cstdlib>
#include <cstring>

static void check(bool result)
{
    if (!result) std::abort();
}

int main()
{
    check(psa_crypto_init() == PSA_SUCCESS);
    admin::Identity identity;
    std::string first, second;
    check(!identity.validate(first));
    check(identity.generate({192, 0, 2, 1}));
    check(identity.validate(first) && first.size() == 64);
    check(identity.validate(second) && first == second);
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    check(mbedtls_x509_crt_parse_der(&cert, identity.certificate(), identity.cert_len) == 0);
    uint32_t flags = 0;
    for (const char* name : {"stackchan.local", "192.0.2.1"}) {
        check(mbedtls_x509_crt_verify(&cert, &cert, nullptr, name, &flags, nullptr, nullptr) == 0);
    }
    check(mbedtls_x509_crt_verify(&cert, &cert, nullptr, "other.local", &flags, nullptr, nullptr) != 0);
    check((flags & MBEDTLS_X509_BADCERT_CN_MISMATCH) != 0);
    mbedtls_x509_crt_free(&cert);
    admin::Identity other;
    check(other.generate({192, 0, 2, 1}) && other.validate(second) && first != second);
    std::memcpy(other.key, identity.key, sizeof(other.key));
    other.key_len = identity.key_len;
    check(!other.validate(second));

    admin::Password a{}, b{};
    const std::string sample(12, 'x');
    check(!a.make("short") && !a.make(std::string(129, 'x')));
    check(a.make(sample) && b.make(sample));
    check(std::memcmp(a.salt, b.salt, sizeof(a.salt)) != 0);
    check(a.matches(sample) && !a.matches(sample + "x"));
    check(!a.matches(sample + '\0'));
    check(b.make(std::string(128, 'y')) && !b.matches(sample));

    admin::Session session;
    check(!session.accepts("", 0));
    check(session.issue(1));
    std::string token = session.token();
    check(session.accepts(token, 1800) && !session.accepts(token, 1801));
    check(!session.accepts(token.substr(0, 63), 10));
    check(session.issue(1802) && !session.accepts(token, 1803));
    token = session.token();
    session.clear();
    check(!session.accepts(token, 1804));

    admin::Attempts attempts;
    for (int i = 0; i < 5; ++i) {
        check(!attempts.blocked(0));
        attempts.failed(0);
    }
    check(attempts.blocked(59) && !attempts.blocked(60));
    attempts.reset();
    check(!attempts.blocked(0));
}
