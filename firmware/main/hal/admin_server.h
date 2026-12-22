/* SPDX-License-Identifier: MIT */
#pragma once

#include <cJSON.h>
#include <esp_http_server.h>
#include <string_view>

namespace hal_openai {

// Only called by the HTTPS dispatcher after checking the session and POST headers.
esp_err_t serve_admin_request(httpd_req_t* req, std::string_view path, cJSON* payload);

}  // namespace hal_openai
