/* SPDX-License-Identifier: MIT */
#pragma once

#include <string>
#include <string_view>

namespace tls_endpoint {

// Keep the HTTP and esp-ml307 WebSocket parsers on the same origin. The
// latter treats the first colon anywhere after "://" as a port separator.
inline bool valid_base_url(std::string_view url)
{
    constexpr std::string_view scheme = "https://";
    if (url.substr(0, scheme.size()) != scheme) return false;
    url.remove_prefix(scheme.size());
    for (unsigned char c : url) {
        if (c <= ' ' || c == 0x7f || c == '\\' || c == '?' || c == '#') return false;
    }

    const auto slash = url.find('/');
    if (slash != std::string_view::npos && url.find(':', slash) != std::string_view::npos) return false;
    const auto authority = url.substr(0, slash);
    const auto colon = authority.find(':');
    auto host = authority.substr(0, colon);
    if (host.size() > 253) return false;
    for (;;) {
        const auto dot = host.find('.');
        const auto label = host.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        if (label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") !=
            std::string_view::npos) return false;
        if (dot == std::string_view::npos) break;
        host.remove_prefix(dot + 1);
    }
    if (colon == std::string_view::npos) return true;
    const auto port = authority.substr(colon + 1);
    if (port.empty() || port.size() > 5) return false;
    unsigned number = 0;
    for (char c : port) {
        if (c < '0' || c > '9') return false;
        number = number * 10 + (c - '0');
    }
    return number > 0 && number <= 65535;
}

inline std::string websocket_base_url(std::string_view base)
{
    if (!valid_base_url(base)) return {};
    return "wss://" + std::string(base.substr(8));
}

}  // namespace tls_endpoint
