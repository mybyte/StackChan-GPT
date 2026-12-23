/* SPDX-License-Identifier: MIT */
#include "admin_server.h"
#include "admin_identity_store.h"
#include "admin_pages.h"
#include "hal_openai.h"
#include "hal_sd_backup.h"
#include "local_wake.h"

#include <esp_https_server.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <lwip/sockets.h>
#include <mbedtls/platform_util.h>
#include <nvs.h>
#include <psa/crypto.h>
#include <wifi_manager.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <memory>
#include <mutex>
#include <new>

namespace hal_openai {
namespace {

constexpr char kCookie[] = "__Host-stackchan";
constexpr char kNvs[] = "web_admin";
constexpr char kIdentityKey[] = "identity_v1";
// Serializes server startup and SD restore so neither can replace the other's identity.
std::mutex lifecycle;
httpd_handle_t https = nullptr;
httpd_handle_t redirect = nullptr;
std::string fingerprint;
std::atomic<bool> configured{false};
std::atomic<uint32_t> setup_code{0};

// Accessed by the single HTTPS task while the server is running.
admin::Session session;
admin::Attempts attempts;
admin::Password password{};

int64_t seconds()
{
    return esp_timer_get_time() / 1000000;
}

bool store(const char* key, const void* value, size_t size)
{
    nvs_handle_t handle;
    if (nvs_open(kNvs, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_blob(handle, key, value, size) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

esp_err_t load(const char* key, void* value, size_t size)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNvs, NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    size_t read = size;
    err = nvs_get_blob(handle, key, value, &read);
    nvs_close(handle);
    return err == ESP_OK && read != size ? ESP_ERR_INVALID_SIZE : err;
}

admin::IdentityState read_identity_locked(admin::Identity& identity, std::string& digest)
{
    using admin::IdentityState;
    const auto saved = psa_crypto_init() == PSA_SUCCESS ? load(kIdentityKey, &identity, sizeof(identity)) : ESP_FAIL;
    if (saved == ESP_OK && identity.validate(digest)) return IdentityState::Valid;

    identity.cert_len = identity.key_len = 0;
    mbedtls_platform_zeroize(identity.key, sizeof(identity.key));
    return saved == ESP_ERR_NVS_NOT_FOUND ? IdentityState::Missing : IdentityState::Error;
}

bool init_security(admin::Identity& identity)
{
    const auto saved = read_identity_locked(identity, fingerprint);
    if (saved == admin::IdentityState::Error) return false;
    if (saved == admin::IdentityState::Missing) {
        std::array<uint8_t, 4> address;
        const auto ip = WifiManager::GetInstance().GetIpAddress();
        if (inet_pton(AF_INET, ip.c_str(), address.data()) != 1 || !identity.generate(address) ||
            !identity.validate(fingerprint) || !store(kIdentityKey, &identity, sizeof(identity))) return false;
        hal_sd_backup::request_save();
    }

    // Only absence allows setup. Never reset a password after a storage or format error.
    const auto status = load("password_v1", &password, sizeof(password));
    if (status != ESP_ERR_NVS_NOT_FOUND && (status != ESP_OK || !password.valid())) return false;
    configured = status == ESP_OK;
    setup_code = 0;
    session.clear();
    return true;
}

esp_err_t reply(httpd_req_t* req, const char* status, const char* body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

esp_err_t unavailable(httpd_req_t* req)
{
    return reply(req, "503 Service Unavailable", R"({"ok":false,"message":"Admin storage or security service unavailable."})");
}

esp_err_t upload_wake_word(httpd_req_t* req)
{
    // Close rather than draining an incomplete or oversized binary request.
    auto reject = [req](const char* status, const char* message) {
        httpd_resp_set_hdr(req, "Connection", "close");
        reply(req, status, message);
        return ESP_FAIL;
    };
    if (req->content_len != local_wake::Detector::kFileSize) {
        return reject("400 Bad Request", R"({"ok":false,"message":"Choose a 74,000-byte wake model."})");
    }

    struct Stream {
        httpd_req_t* request;
        int64_t deadline;
    } stream{req, seconds() + 20};
    auto read = [](void* source, char* buffer, size_t count) -> int {
        auto& stream = *static_cast<Stream*>(source);
        if (seconds() >= stream.deadline) return -1;
        return httpd_req_recv(stream.request, buffer, count);
    };
    switch (local_wake::upload(&stream, read)) {
        case local_wake::Upload::Unsupported:
            return reject("409 Conflict", R"({"ok":false,"message":"This firmware configuration does not support personal wake words."})");
        case local_wake::Upload::NoMemory:
            return reject("503 Service Unavailable", R"({"ok":false,"message":"Insufficient memory. Retry when StackChan is idle."})");
        case local_wake::Upload::Incomplete:
            return reject("408 Request Timeout", R"({"ok":false,"message":"Upload interrupted. Please try again."})");
        case local_wake::Upload::Invalid:
            return reply(req, "400 Bad Request", R"({"ok":false,"message":"Invalid or damaged wake model. Export it again with train.py."})");
        case local_wake::Upload::NoCard:
            return reply(req, "503 Service Unavailable", R"({"ok":false,"message":"Cannot access microSD. Check the card and retry."})");
        case local_wake::Upload::WriteError:
            return reply(req, "500 Internal Server Error", R"({"ok":false,"message":"Could not save and verify wake.bin. Check free space and write access."})");
        case local_wake::Upload::Activated:
            break;
    }
    // The label comes from the model, so return it with JSON escaping.
    char body[256] = {};
    cJSON* result = cJSON_CreateObject();
    const bool encoded = result && cJSON_AddBoolToObject(result, "ok", true) &&
                         cJSON_AddStringToObject(result, "localWakeWord", local_wake::status().c_str()) &&
                         cJSON_PrintPreallocated(result, body, sizeof(body), false);
    cJSON_Delete(result);
    return reply(req, "200 OK", encoded ? body : R"({"ok":true})");
}

bool count_namespace(const char* name, size_t& entries)
{
    nvs_handle_t handle;
    const auto opened = nvs_open(name, NVS_READONLY, &handle);
    if (opened == ESP_ERR_NVS_NOT_FOUND) {
        entries = 0;
        return true;
    }
    if (opened != ESP_OK) return false;
    const auto result = nvs_get_used_entry_count(handle, &entries);
    nvs_close(handle);
    if (result != ESP_OK) return false;
    ++entries;  // The namespace itself takes one additional entry.
    return true;
}

esp_err_t storage_usage(httpd_req_t* req)
{
    const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS,
                                                     NVS_DEFAULT_PART_NAME);
    nvs_stats_t stats{};
    if (!partition || nvs_get_stats(NVS_DEFAULT_PART_NAME, &stats) != ESP_OK) {
        return reply(req, "503 Service Unavailable", R"({"ok":false,"message":"Storage usage is unavailable."})");
    }

    // Namespace counts are separate reads. Keep the totals if a concurrent write
    // makes the breakdown inconsistent or a namespace cannot be inspected.
    size_t admin, openai, wifi;
    char groups[96] = "null";
    if (count_namespace(kNvs, admin) && count_namespace("openai", openai) && count_namespace("wifi", wifi) &&
        admin + openai + wifi <= stats.used_entries) {
        std::snprintf(groups, sizeof(groups), R"({"admin":%zu,"openai":%zu,"wifi":%zu,"other":%zu})",
                      admin, openai, wifi, stats.used_entries - admin - openai - wifi);
    }
    // free_entries includes the page NVS reserves for garbage collection.
    char body[224];
    std::snprintf(body, sizeof(body), R"({"sizeBytes":%zu,"usedEntries":%zu,"availableEntries":%zu,"groups":%s})",
                  static_cast<size_t>(partition->size), stats.used_entries, stats.available_entries, groups);
    return reply(req, "200 OK", body);
}

esp_err_t sign_in(httpd_req_t* req)
{
    attempts.reset();
    if (!session.issue(seconds())) return unavailable(req);
    std::string cookie = std::string(kCookie) + "=" + session.token() +
                         "; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=1800";
    if (httpd_resp_set_hdr(req, "Set-Cookie", cookie.c_str()) != ESP_OK) return unavailable(req);
    return reply(req, "200 OK", R"({"ok":true})");
}

std::string_view field(cJSON* payload, const char* key)
{
    const char* value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, key));
    return value ? value : "";
}

esp_err_t authenticate(httpd_req_t* req, std::string_view path, cJSON* payload)
{
    if (attempts.blocked(seconds())) {
        return reply(req, "429 Too Many Requests", R"({"ok":false,"message":"Too many attempts. Wait one minute."})");
    }
    const auto next = field(payload, "password");
    const bool setup = path == "/api/setup";
    const bool login = path == "/api/login";
    const bool needs_setup = !configured.load();
    if (setup != needs_setup) {
        return reply(req, "409 Conflict", R"({"ok":false,"message":"Reload this page to continue."})");
    }
    // A code exists only while the physical setup screen is open.
    const auto code = setup_code.load();
    const bool verified = setup ? (code && field(payload, "code") == std::to_string(code))
                                : password.matches(login ? next : field(payload, "currentPassword"));
    if (!verified) {
        attempts.failed(seconds());
        return reply(req, "403 Forbidden", R"({"ok":false,"message":"Incorrect password or setup code."})");
    }
    if (login) return sign_in(req);
    if (next.size() < 12 || next.size() > 128) {
        return reply(req, "400 Bad Request", R"({"ok":false,"message":"Use 12 to 128 UTF-8 bytes."})");
    }

    admin::Password replacement{};
    if (!replacement.make(next) || !store("password_v1", &replacement, sizeof(replacement))) {
        return unavailable(req);
    }
    password = replacement;
    configured = true;
    setup_code = 0;
    return sign_in(req);
}

struct Payload {
    cJSON* json = nullptr;

    // Only flat objects are used by the portal. Bound recursion before
    // invoking cJSON on the HTTPS task's small stack, including before login.
    static bool flat_object(std::string_view body)
    {
        bool quoted = false, started = false;
        for (size_t i = 0; i < body.size(); ++i) {
            if (quoted && body[i] == '\\') {
                // cJSON cannot represent an embedded NUL in a string.
                if (body.substr(i, 6) == "\\u0000") return false;
                ++i;
            } else if (body[i] == '"') {
                quoted = !quoted;
            } else if (!quoted && (body[i] == '[' || body[i] == '{')) {
                if (started || body[i] == '[') return false;
                started = true;
            }
        }
        return started && !quoted;
    }

    ~Payload()
    {
        for (auto* item = json ? json->child : nullptr; item; item = item->next) {
            if (item->valuestring) mbedtls_platform_zeroize(item->valuestring, strlen(item->valuestring));
        }
        cJSON_Delete(json);
    }

    bool read(httpd_req_t* req)
    {
        if (req->content_len == 0 || req->content_len > 4096) return false;
        std::string body(req->content_len, '\0');
        size_t used = 0;
        while (used < body.size()) {
            int n = httpd_req_recv(req, body.data() + used, body.size() - used);
            if (n <= 0) break;
            used += n;
        }
        if (used == body.size() && body.find('\0') == body.npos && flat_object(body)) {
            json = cJSON_ParseWithOpts(body.c_str(), nullptr, true);
        }
        mbedtls_platform_zeroize(body.data(), body.size());
        return cJSON_IsObject(json);
    }
};

esp_err_t dispatch(httpd_req_t* req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; "
                       "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");

    const std::string_view uri(req->uri);
    const auto path = uri.substr(0, uri.find('?'));
    const bool post = req->method == HTTP_POST;
    char cookie[65]{};
    size_t size = sizeof(cookie);
    const bool signed_in = configured && httpd_req_get_cookie_val(req, kCookie, cookie, &size) == ESP_OK &&
                           session.accepts(cookie, seconds());
    if (!signed_in && req->method == HTTP_GET && (path == "/" || path == "/web-search")) {
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_sendstr(req, configured ? kLoginHtml.data() : kSetupHtml.data());
    }
    if (!signed_in && !(post && (path == "/api/login" || path == "/api/setup"))) {
        return reply(req, "401 Unauthorized", R"({"ok":false,"message":"Sign in to continue."})");
    }
    if (req->method == HTTP_GET && path == "/api/nvs") return storage_usage(req);
    Payload payload;
    if (post) {
        // Require a non-simple request. No CORS preflight is granted to other origins.
        char marker[2]{}, type[32]{};
        if (httpd_req_get_hdr_value_str(req, "X-StackChan", marker, sizeof(marker)) != ESP_OK ||
            strcmp(marker, "1") != 0 ||
            httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK) {
            return reply(req, "403 Forbidden", R"({"ok":false,"message":"Expected a same-origin request."})");
        }
        if (path == "/api/wake-word") {
            if (strcasecmp(type, "application/octet-stream") != 0) {
                return reply(req, "415 Unsupported Media Type", R"({"ok":false,"message":"Send the binary wake model as application/octet-stream."})");
            }
            return upload_wake_word(req);
        }
        // The authenticated prompt upload is a text stream. Keep the small JSON
        // limit for settings, passwords and all unauthenticated requests.
        if (path == "/api/system-prompt") {
            if (strcasecmp(type, "text/plain") && strcasecmp(type, "text/plain; charset=utf-8")) {
                return reply(req, "415 Unsupported Media Type", R"({"ok":false,"message":"Send plain UTF-8 text."})");
            }
            return serve_admin_request(req, path, nullptr);
        }
        if (strcmp(type, "application/json") != 0) {
            return reply(req, "403 Forbidden", R"({"ok":false,"message":"Expected a same-origin JSON request."})");
        }
        if (path == "/api/config" && req->content_len > 4096) {
            return reply(req, "413 Payload Too Large",
                         R"({"ok":false,"message":"Save long prompts separately at /api/system-prompt."})");
        }
        if (!payload.read(req)) {
            return reply(req, "400 Bad Request", R"({"ok":false,"message":"Invalid JSON or request size."})");
        }
        if (path == "/api/login" || path == "/api/setup" || path == "/api/password") {
            return authenticate(req, path, payload.json);
        }
        if (path == "/api/logout") {
            session.clear();
            httpd_resp_set_hdr(req, "Set-Cookie", "__Host-stackchan=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0");
            return reply(req, "200 OK", R"({"ok":true})");
        }
    }
    return serve_admin_request(req, path, payload.json);
}

esp_err_t upgrade(httpd_req_t* req)
{
    // Do not reflect an arbitrary Host header or invoke any application handler on port 80.
    std::string location = get_web_config_url();
    char host[32]{};
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK &&
        (strcasecmp(host, "stackchan.local") == 0 || strcasecmp(host, "stackchan.local:80") == 0)) {
        location = "https://stackchan.local/";
    }
    if (req->uri[0] == '/' && !strpbrk(req->uri, "\r\n")) location += req->uri + 1;
    httpd_resp_set_status(req, "308 Permanent Redirect");
    httpd_resp_set_hdr(req, "Location", location.c_str());
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, nullptr, 0);
}

void stop_locked()
{
    if (redirect) httpd_stop(redirect);
    if (https) httpd_ssl_stop(https);
    redirect = nullptr;
    https = nullptr;
    setup_code = 0;
    session.clear();
    fingerprint.clear();
}

}  // namespace

bool start_web_config_server()
{
    std::lock_guard<std::mutex> guard(lifecycle);
    if (https) return true;
    std::unique_ptr<admin::Identity> identity(new (std::nothrow) admin::Identity{});
    if (!identity || !init_security(*identity)) {
        fingerprint.clear();
        ESP_LOGE("Admin", "Could not initialize device identity or admin credentials");
        return false;
    }

    httpd_ssl_config_t tls = HTTPD_SSL_CONFIG_DEFAULT();
    tls.transport_mode = HTTPD_SSL_TRANSPORT_SECURE;
    tls.port_secure = 443;
    tls.httpd.max_open_sockets = 3;
    tls.httpd.stack_size = std::max<size_t>(tls.httpd.stack_size, 12288);
    tls.httpd.uri_match_fn = httpd_uri_match_wildcard;
    tls.servercert = identity->certificate();
    tls.servercert_len = identity->cert_len;
    tls.prvtkey_pem = identity->private_key();
    tls.prvtkey_len = identity->key_len;

    httpd_config_t plain = HTTPD_DEFAULT_CONFIG();
    plain.server_port = 80;
    plain.max_open_sockets = 2;
    plain.lru_purge_enable = true;
    plain.uri_match_fn = httpd_uri_match_wildcard;
    // The two HTTPD tasks must have distinct control ports.
    plain.ctrl_port = tls.httpd.ctrl_port - 1;
    httpd_uri_t secure_route = {.uri = "*", .method = static_cast<httpd_method_t>(HTTP_ANY), .handler = dispatch};
    httpd_uri_t upgrade_route = {.uri = "*", .method = static_cast<httpd_method_t>(HTTP_ANY), .handler = upgrade};

    if (httpd_ssl_start(&https, &tls) != ESP_OK ||
        httpd_register_uri_handler(https, &secure_route) != ESP_OK ||
        httpd_start(&redirect, &plain) != ESP_OK ||
        httpd_register_uri_handler(redirect, &upgrade_route) != ESP_OK) {
        stop_locked();
        ESP_LOGE("Admin", "Failed to start HTTPS portal and redirect");
        return false;
    }
    return true;
}

void stop_web_config_server()
{
    std::lock_guard<std::mutex> guard(lifecycle);
    stop_locked();
}

bool is_web_config_server_running()
{
    std::lock_guard<std::mutex> guard(lifecycle);
    return https != nullptr;
}

std::string get_web_config_url()
{
    const auto ip = WifiManager::GetInstance().GetIpAddress();
    return ip.empty() ? "https://stackchan.local/" : "https://" + ip + "/";
}

std::string web_certificate_fingerprint()
{
    std::lock_guard<std::mutex> guard(lifecycle);
    return fingerprint;
}

uint32_t web_setup_code()
{
    return configured ? 0 : setup_code.load();
}

void show_web_setup_code(bool visible)
{
    setup_code = visible && !configured ? 10000000 + esp_random() % 90000000 : 0;
}

}  // namespace hal_openai

namespace admin {

IdentityState read_identity(Identity& out)
{
    std::lock_guard<std::mutex> guard(hal_openai::lifecycle);
    std::string digest;
    return hal_openai::read_identity_locked(out, digest);
}

bool restore_identity(const Identity& identity)
{
    std::lock_guard<std::mutex> guard(hal_openai::lifecycle);
    // A length query detects an existing blob without copying the private key.
    if (hal_openai::load(hal_openai::kIdentityKey, nullptr, sizeof(identity)) != ESP_ERR_NVS_NOT_FOUND) return false;
    std::string digest;
    return psa_crypto_init() == PSA_SUCCESS && identity.validate(digest) &&
           hal_openai::store(hal_openai::kIdentityKey, &identity, sizeof(identity));
}

}  // namespace admin
