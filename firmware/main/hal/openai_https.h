/* SPDX-License-Identifier: MIT */
#pragma once

#include "tls_endpoint.h"

#include <esp_crt_bundle.h>
#include <esp_http_client.h>

namespace hal_openai {

// Use for every request, including diagnostics. Stored and restored settings
// can predate validation in the portal. Keep the URL alive through client init.
inline bool configure_https(esp_http_client_config_t& config, const std::string& url)
{
    if (!tls_endpoint::valid_base_url(url)) return false;
    config.url                         = url.c_str();
    config.transport_type              = HTTP_TRANSPORT_OVER_SSL;
    config.crt_bundle_attach           = esp_crt_bundle_attach;
    config.skip_cert_common_name_check = false;
    config.disable_auto_redirect       = true;
    return true;
}

}  // namespace hal_openai
