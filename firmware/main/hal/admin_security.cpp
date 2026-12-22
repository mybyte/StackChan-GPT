/* SPDX-License-Identifier: MIT */
#include "admin_security.h"

extern "C" {
#include <mbedtls/constant_time.h>
}
#include <mbedtls/platform_util.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

namespace admin {
namespace {

void hex(const uint8_t* bytes, size_t count, char* out)
{
    constexpr char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < count; ++i) {
        out[2 * i]     = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
}

bool derive(const Password& record, std::string_view password, uint8_t (&result)[32])
{
    if (password.size() < 12 || password.size() > 128 || password.find('\0') != password.npos) return false;

    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    const bool ok =
        psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256)) == PSA_SUCCESS &&
        psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, record.iterations) == PSA_SUCCESS &&
        psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, record.salt, sizeof(record.salt)) == PSA_SUCCESS &&
        psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD,
                                       reinterpret_cast<const uint8_t*>(password.data()), password.size()) == PSA_SUCCESS &&
        psa_key_derivation_output_bytes(&op, result, sizeof(result)) == PSA_SUCCESS;
    psa_key_derivation_abort(&op);
    return ok;
}

}  // namespace

Identity::~Identity()
{
    mbedtls_platform_zeroize(key, sizeof(key));
}

bool Identity::generate(std::array<uint8_t, 4> ipv4)
{
    uint8_t serial[16];
    if (psa_generate_random(serial, sizeof(serial)) != PSA_SUCCESS) return false;
    serial[0] = (serial[0] & 0x7f) | 0x40;  // Positive, nonzero X.509 serial.

    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attrs, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attrs, 256);
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&attrs, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t id = 0;
    if (psa_generate_key(&attrs, &id) != PSA_SUCCESS) return false;
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    const int rc = mbedtls_pk_copy_from_psa(id, &pk);
    psa_destroy_key(id);

    mbedtls_x509write_cert crt;
    mbedtls_x509write_crt_init(&crt);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &pk);
    mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
    uint8_t hostname[] = "stackchan.local";
    mbedtls_x509_san_list dns{}, ip{};
    dns.node.type = MBEDTLS_X509_SAN_DNS_NAME;
    dns.node.san.unstructured_name.p = hostname;
    dns.node.san.unstructured_name.len = sizeof(hostname) - 1;
    dns.next = &ip;
    ip.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    ip.node.san.unstructured_name.p = ipv4.data();
    ip.node.san.unstructured_name.len = ipv4.size();

    // The RTC may still be unset before the first SNTP sync. Keep the same
    // self-signed identity across reboots and DHCP address changes.
    constexpr char name[] = "CN=stackchan.local";
    const bool ready = rc == 0 &&
        mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial)) == 0 &&
        mbedtls_x509write_crt_set_subject_name(&crt, name) == 0 &&
        mbedtls_x509write_crt_set_issuer_name(&crt, name) == 0 &&
        mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20450101000000") == 0 &&
        mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1) == 0 &&
        mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) == 0 &&
        mbedtls_x509write_crt_set_subject_alternative_name(&crt, &dns) == 0;
    const int cert_size = ready ? mbedtls_x509write_crt_der(&crt, cert, sizeof(cert)) : -1;
    const int key_size  = ready ? mbedtls_pk_write_key_der(&pk, key, sizeof(key)) : -1;
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    if (cert_size <= 0 || key_size <= 0) return false;
    cert_len = cert_size;
    key_len  = key_size;
    return true;
}

bool Identity::validate(std::string& fingerprint) const
{
    if (!cert_len || cert_len > sizeof(cert) || !key_len || key_len > sizeof(key)) return false;
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    const bool valid = mbedtls_x509_crt_parse_der(&crt, certificate(), cert_len) == 0 &&
                       mbedtls_pk_parse_key(&pk, private_key(), key_len, nullptr, 0) == 0 &&
                       mbedtls_pk_check_pair(&crt.pk, &pk) == 0;
    mbedtls_x509_crt_free(&crt);
    mbedtls_pk_free(&pk);
    uint8_t digest[32];
    size_t written;
    if (!valid || psa_hash_compute(PSA_ALG_SHA_256, certificate(), cert_len, digest,
                                   sizeof(digest), &written) != PSA_SUCCESS || written != sizeof(digest)) return false;
    fingerprint.resize(2 * sizeof(digest));
    hex(digest, sizeof(digest), fingerprint.data());
    return true;
}

bool Password::make(std::string_view password)
{
    // Keep the work factor in NVS so it can be raised independently of existing logins.
    iterations = 30000;
    return psa_generate_random(salt, sizeof(salt)) == PSA_SUCCESS && derive(*this, password, verifier);
}

bool Password::valid() const
{
    return iterations >= 30000 && iterations <= 1000000;
}

bool Password::matches(std::string_view password) const
{
    uint8_t candidate[sizeof(verifier)];
    const bool match = valid() && derive(*this, password, candidate) &&
                       mbedtls_ct_memcmp(candidate, verifier, sizeof(candidate)) == 0;
    mbedtls_platform_zeroize(candidate, sizeof(candidate));
    return match;
}

void Session::clear()
{
    expires_ = 0;
    mbedtls_platform_zeroize(token_, sizeof(token_));
}

bool Session::issue(int64_t now)
{
    clear();
    uint8_t bytes[32];
    if (psa_generate_random(bytes, sizeof(bytes)) != PSA_SUCCESS) return false;
    hex(bytes, sizeof(bytes), token_);
    mbedtls_platform_zeroize(bytes, sizeof(bytes));
    expires_ = now + 30 * 60;
    return true;
}

bool Session::accepts(std::string_view cookie, int64_t now) const
{
    return now < expires_ && cookie.size() == sizeof(token_) - 1 &&
           mbedtls_ct_memcmp(token_, cookie.data(), cookie.size()) == 0;
}

void Attempts::failed(int64_t now)
{
    if (++failures_ >= 5) {
        blocked_until_ = now + 60;
        failures_ = 0;
    }
}

}  // namespace admin
