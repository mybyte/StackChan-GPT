/* SPDX-License-Identifier: MIT */
#include "hal/tls_endpoint.h"

#include <cstdlib>
#include <iostream>

static void check(bool passed, std::string_view label)
{
    if (!passed) {
        std::cerr << "Failed endpoint policy check: " << label << '\n';
        std::exit(1);
    }
}

int main()
{
    using tls_endpoint::valid_base_url;
    using tls_endpoint::websocket_base_url;
    check(valid_base_url("https://api.openai.com/v1"), "default endpoint");
    check(valid_base_url("https://192.0.2.1:65535"), "IPv4 and explicit port");
    check(websocket_base_url("https://proxy.local:8443/openai/v1") == "wss://proxy.local:8443/openai/v1",
          "preserve custom authority and path for WSS");
    for (const auto* invalid : {
             "", "http://example.org/v1", "ws://example.org", "wss://example.org",
             "https://", "https:///v1", "https://:443/v1", "https://user@example.org/v1",
             "https://-example.org", "https://example..org", "https://example.org./v1",
             "https://example.org:", "https://example.org:0", "https://example.org:65536/v1",
             "https://example.org:abc", "https://example.org:443:80", "https://example.org/v1:443",
             "https://example.org/v1?foo", "https://example.org/#a", "https://example.org\\path",
             "https://example.org /v1", "https://example.org/v1\r\nX-Test: value",
         }) {
        check(!valid_base_url(invalid) && websocket_base_url(invalid).empty(), invalid);
    }
    using namespace std::string_view_literals;
    check(!valid_base_url("https://example.org/\0v1"sv), "embedded null");
}
