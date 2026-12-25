#pragma once

#include <stdbool.h>
#include "esp_http_server.h"
#include "ws_manager.h"
#include "api_usecases.h"
#include "web_auth.h"

bool http_routes_register(httpd_handle_t server, ws_manager_handle_t ws_manager, api_usecases_handle_t usecases,
                          web_auth_handle_t web_auth);
