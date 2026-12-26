#include "web_auth_http.h"

#include "cJSON.h"
#include "esp_log.h"
#include "http_error.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "WEB_AUTH";

#define SESSION_COOKIE "zgw_session"
/* Shows that this browser signed in before; it does not sign in by itself. */
#define DEVICE_COOKIE "zgw_device"
/* The server ends idle sessions itself; browsers cap this at about 400 days. */
#define COOKIE_MAX_AGE_S (365 * 24 * 60 * 60)
#define MAX_BODY_LEN 511
#define MAX_OPEN_SOCKETS 16

/* One byte longer than allowed, so that an over-long password is noticed. */
typedef struct {
    char password[WEB_AUTH_PASSWORD_MAX_LEN + 2];
    char old_password[WEB_AUTH_PASSWORD_MAX_LEN + 2];
} auth_request_t;

static bool read_session_token(httpd_req_t *req, char out[WEB_AUTH_TOKEN_LEN + 1])
{
    size_t size = WEB_AUTH_TOKEN_LEN + 1;
    return httpd_req_get_cookie_val(req, SESSION_COOKIE, out, &size) == ESP_OK;
}

bool web_auth_http_is_signed_in(web_auth_handle_t auth, httpd_req_t *req)
{
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
    return read_session_token(req, token) && web_auth_check(auth, token);
}

/* IPv4 address, or the /64 network of an IPv6 one, because a device can pick any address inside it. */
static uint64_t client_id(httpd_req_t *req)
{
    struct sockaddr_storage addr = {0};
    socklen_t len = sizeof(addr);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&addr, &len) != 0) {
        return 0;
    }
    uint64_t id = 0;
    if (addr.ss_family == AF_INET) {
        id = ((const struct sockaddr_in *)&addr)->sin_addr.s_addr;
    }
#if CONFIG_LWIP_IPV6
    if (addr.ss_family == AF_INET6) {
        const uint8_t *bytes = (const uint8_t *)&((const struct sockaddr_in6 *)&addr)->sin6_addr;
        static const uint8_t mapped_prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
        if (memcmp(bytes, mapped_prefix, sizeof(mapped_prefix)) == 0) {
            memcpy(&id, bytes + 12, 4);
        } else {
            memcpy(&id, bytes, sizeof(id));
        }
    }
#endif
    return id;
}

typedef struct {
    web_auth_client_t client;
    char device[WEB_AUTH_DEVICE_LEN + 1];
    char session[WEB_AUTH_TOKEN_LEN + 1];
} request_client_t;

static const web_auth_client_t *read_client(httpd_req_t *req, request_client_t *out)
{
    size_t size = sizeof(out->device);
    bool has_device = httpd_req_get_cookie_val(req, DEVICE_COOKIE, out->device, &size) == ESP_OK;
    bool has_session = read_session_token(req, out->session);
    out->client = (web_auth_client_t){
        .address = client_id(req),
        .device = has_device ? out->device : NULL,
        .session = has_session ? out->session : NULL,
    };
    return &out->client;
}

/* Browsers cannot send this type across sites without a preflight, so other sites cannot submit these forms. */
static bool has_json_content_type(httpd_req_t *req)
{
    static const char expected[] = "application/json";
    char value[64] = {0};
    esp_err_t ret = httpd_req_get_hdr_value_str(req, "Content-Type", value, sizeof(value));
    if (ret != ESP_OK || strncasecmp(value, expected, sizeof(expected) - 1) != 0) {
        return false;
    }
    char next = value[sizeof(expected) - 1];
    return next == '\0' || next == ';' || next == ' ';
}

static bool copy_password(const cJSON *root, const char *key, char out[WEB_AUTH_PASSWORD_MAX_LEN + 2])
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || !item->valuestring) {
        return false;
    }
    /* One extra byte keeps an over-long password over-long, so it is rejected instead of truncated. */
    strlcpy(out, item->valuestring, WEB_AUTH_PASSWORD_MAX_LEN + 2);
    mbedtls_platform_zeroize(item->valuestring, strlen(item->valuestring));
    return true;
}

/* Sends the error response itself and returns false when the request is unusable. */
static bool read_request(httpd_req_t *req, bool need_old_password, auth_request_t *out)
{
    if (!has_json_content_type(req)) {
        (void)http_error_send(req, 415, "unsupported_media_type", "Content-Type must be application/json");
        return false;
    }
    if (req->content_len == 0 || req->content_len > MAX_BODY_LEN) {
        (void)http_error_send(req, 400, "invalid_argument", "Invalid request size");
        return false;
    }

    char body[MAX_BODY_LEN + 1];
    size_t received = 0;
    while (received < req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            (void)http_error_send(req, 400, "invalid_argument", "Incomplete request");
            return false;
        }
        received += (size_t)ret;
    }
    body[received] = '\0';

    cJSON *root = cJSON_Parse(body);
    mbedtls_platform_zeroize(body, sizeof(body));
    bool ok = root && copy_password(root, "password", out->password) &&
              (!need_old_password || copy_password(root, "old_password", out->old_password));
    cJSON_Delete(root);
    if (!ok) {
        (void)http_error_send(req, 400, "invalid_argument", "Invalid request");
    }
    return ok;
}

static esp_err_t send_result(httpd_req_t *req, web_auth_result_t result, const web_auth_tokens_t *tokens)
{
    web_auth_handle_t auth = (web_auth_handle_t)req->user_ctx;
    char message[64];
    char retry_after[12];

    switch (result) {
    case WEB_AUTH_OK: {
        char session[160];
        char device[160];
        snprintf(session, sizeof(session), SESSION_COOKIE "=%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Strict",
                 tokens->session, COOKIE_MAX_AGE_S);
        httpd_resp_set_hdr(req, "Set-Cookie", session);
        snprintf(device, sizeof(device), DEVICE_COOKIE "=%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Strict",
                 tokens->device, COOKIE_MAX_AGE_S);
        if (tokens->device[0] != '\0') {
            httpd_resp_set_hdr(req, "Set-Cookie", device);
        }
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return http_success_send(req, "Signed in");
    }
    case WEB_AUTH_WRONG_PASSWORD:
        ESP_LOGW(TAG, "Wrong web password");
        return http_error_send(req, 403, "wrong_password", "Wrong password");
    case WEB_AUTH_LOCKED: {
        request_client_t from;
        snprintf(retry_after, sizeof(retry_after), "%u", (unsigned)web_auth_retry_after_s(auth, read_client(req, &from)));
        snprintf(message, sizeof(message), "Too many attempts, retry in %s s", retry_after);
        httpd_resp_set_hdr(req, "Retry-After", retry_after);
        return http_error_send(req, 429, "too_many_attempts", message);
    }
    case WEB_AUTH_INVALID_PASSWORD:
        return http_error_send(req, 400, "invalid_password", "Password must be 8 to 64 bytes long");
    case WEB_AUTH_NOT_CONFIGURED:
        return http_error_send(req, 409, "setup_required", "Password is not set yet");
    case WEB_AUTH_ALREADY_CONFIGURED:
        return http_error_send(req, 409, "already_configured", "Password is already set");
    case WEB_AUTH_STORAGE_ERROR:
        ESP_LOGE(TAG, "Web password storage failed");
        return http_error_send(req, 500, "storage_error", "Password storage failed");
    case WEB_AUTH_INTERNAL_ERROR:
    default:
        return http_error_send(req, 500, "internal_error", "Internal error");
    }
}

/* Open WebSockets were authorized once, at the handshake, so revoked sessions must be disconnected. */
static void close_websockets(httpd_handle_t server)
{
    int fds[MAX_OPEN_SOCKETS];
    size_t count = MAX_OPEN_SOCKETS;
    if (httpd_get_client_list(server, &count, fds) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to list web clients");
        return;
    }
    for (size_t i = 0; i < count; i++) {
        if (httpd_ws_get_fd_info(server, fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            (void)httpd_sess_trigger_close(server, fds[i]);
        }
    }
}

esp_err_t web_auth_status_handler(httpd_req_t *req)
{
    web_auth_handle_t auth = (web_auth_handle_t)req->user_ctx;
    char json[64];
    snprintf(json, sizeof(json), "{\"configured\":%s,\"authenticated\":%s}",
             web_auth_is_configured(auth) ? "true" : "false",
             web_auth_http_is_signed_in(auth, req) ? "true" : "false");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return http_success_send_data_json(req, json);
}

esp_err_t web_auth_setup_handler(httpd_req_t *req)
{
    web_auth_handle_t auth = (web_auth_handle_t)req->user_ctx;
    auth_request_t in = {0};
    if (!read_request(req, false, &in)) {
        return ESP_OK;
    }
    web_auth_tokens_t tokens = {0};
    web_auth_result_t result = web_auth_setup(auth, in.password, &tokens);
    mbedtls_platform_zeroize(&in, sizeof(in));
    if (result == WEB_AUTH_OK) {
        ESP_LOGI(TAG, "Web password set");
    }
    return send_result(req, result, &tokens);
}

esp_err_t web_auth_login_handler(httpd_req_t *req)
{
    web_auth_handle_t auth = (web_auth_handle_t)req->user_ctx;
    auth_request_t in = {0};
    if (!read_request(req, false, &in)) {
        return ESP_OK;
    }
    web_auth_tokens_t tokens = {0};
    request_client_t from;
    web_auth_result_t result = web_auth_login(auth, read_client(req, &from), in.password, &tokens);
    mbedtls_platform_zeroize(&in, sizeof(in));
    return send_result(req, result, &tokens);
}

esp_err_t web_auth_password_handler(httpd_req_t *req)
{
    web_auth_handle_t auth = (web_auth_handle_t)req->user_ctx;
    if (!web_auth_http_is_signed_in(auth, req)) {
        return http_error_send(req, 401, "unauthorized", "Sign in required");
    }
    auth_request_t in = {0};
    if (!read_request(req, true, &in)) {
        return ESP_OK;
    }
    web_auth_tokens_t tokens = {0};
    request_client_t from;
    web_auth_result_t result = web_auth_change_password(auth, read_client(req, &from), in.old_password, in.password, &tokens);
    mbedtls_platform_zeroize(&in, sizeof(in));
    if (result == WEB_AUTH_OK) {
        ESP_LOGI(TAG, "Web password changed");
        close_websockets(req->handle);
    }
    return send_result(req, result, &tokens);
}

esp_err_t web_auth_logout_handler(httpd_req_t *req)
{
    web_auth_handle_t auth = (web_auth_handle_t)req->user_ctx;
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
    if (!read_session_token(req, token) || !web_auth_check(auth, token)) {
        return http_error_send(req, 401, "unauthorized", "Sign in required");
    }
    web_auth_logout(auth, token);
    /* Other signed-in pages reconnect on their own. */
    close_websockets(req->handle);
    httpd_resp_set_hdr(req, "Set-Cookie", SESSION_COOKIE "=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
    return http_success_send(req, "Signed out");
}
