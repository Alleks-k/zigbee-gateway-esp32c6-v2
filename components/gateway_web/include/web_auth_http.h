#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "web_auth.h"

/* True when the request carries the cookie of a live session. Sends nothing. */
bool web_auth_http_is_signed_in(web_auth_handle_t auth, httpd_req_t *req);

/* All of these expect web_auth_handle_t in req->user_ctx. */
esp_err_t web_auth_status_handler(httpd_req_t *req);
esp_err_t web_auth_setup_handler(httpd_req_t *req);
esp_err_t web_auth_login_handler(httpd_req_t *req);
esp_err_t web_auth_password_handler(httpd_req_t *req);
esp_err_t web_auth_logout_handler(httpd_req_t *req);
