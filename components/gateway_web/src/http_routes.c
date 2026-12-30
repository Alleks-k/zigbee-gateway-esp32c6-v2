#include "http_routes.h"
#include "api_handlers.h"
#include "http_error.h"
#include "http_static.h"
#include "web_auth_http.h"
#include "ws_manager.h"
#include "esp_log.h"

static const char *TAG = "HTTP_ROUTES";

typedef struct {
    esp_err_t (*handler)(httpd_req_t *req);
    void *user_ctx;
    web_auth_handle_t auth;
} guarded_route_t;

/* Must outlive the server, which keeps pointers to these entries. */
static guarded_route_t s_guarded_routes[36];
static size_t s_guarded_route_count;

static guarded_route_t *add_guarded_route(web_auth_handle_t auth, esp_err_t (*handler)(httpd_req_t *req), void *user_ctx)
{
    if (s_guarded_route_count >= sizeof(s_guarded_routes) / sizeof(s_guarded_routes[0])) {
        ESP_LOGE(TAG, "Too many guarded routes");
        return NULL;
    }
    guarded_route_t *route = &s_guarded_routes[s_guarded_route_count++];
    *route = (guarded_route_t){.handler = handler, .user_ctx = user_ctx, .auth = auth};
    return route;
}

static esp_err_t guarded_handler(httpd_req_t *req)
{
    const guarded_route_t *route = (const guarded_route_t *)req->user_ctx;
    if (!web_auth_http_is_signed_in(route->auth, req)) {
        return http_error_send(req, 401, "unauthorized", "Sign in required");
    }
    req->user_ctx = route->user_ctx;
    return route->handler(req);
}

static esp_err_t ws_handler_route(httpd_req_t *req)
{
    const guarded_route_t *route = (const guarded_route_t *)req->user_ctx;
    /* GET is the handshake; frames that follow carry no cookies. Failing here closes the socket. */
    if (req->method == HTTP_GET && !web_auth_http_is_signed_in(route->auth, req)) {
        ESP_LOGW(TAG, "WebSocket rejected: not signed in");
        return ESP_FAIL;
    }
    return ws_handler_with_handle((ws_manager_handle_t)route->user_ctx, req);
}

static bool register_uri_handler_checked(httpd_handle_t srv, const httpd_uri_t *uri)
{
    esp_err_t ret = httpd_register_uri_handler(srv, uri);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register URI %s: %s", uri->uri, esp_err_to_name(ret));
        return false;
    }
    return true;
}

static bool register_guarded(httpd_handle_t server, const char *uri, httpd_method_t method,
                             esp_err_t (*handler)(httpd_req_t *req), void *user_ctx, web_auth_handle_t auth)
{
    guarded_route_t *route = add_guarded_route(auth, handler, user_ctx);
    if (!route) {
        return false;
    }
    httpd_uri_t def = {.uri = uri, .method = method, .handler = guarded_handler, .user_ctx = route};
    return register_uri_handler_checked(server, &def);
}

#define REGISTER_API_ROUTE_BOTH(_server, _suffix, _method, _handler, _usecases, _ok)                                   \
    do {                                                                                                               \
        (_ok) &= register_guarded((_server), "/api/v1" _suffix, (_method), (_handler), (_usecases), web_auth);         \
        (_ok) &= register_guarded((_server), "/api" _suffix, (_method), (_handler), (_usecases), web_auth);            \
    } while (0)

bool http_routes_register(httpd_handle_t server, ws_manager_handle_t ws_manager, api_usecases_handle_t usecases,
                          web_auth_handle_t web_auth)
{
    if (!web_auth) {
        return false;
    }
    bool ok = true;
    s_guarded_route_count = 0;

    httpd_uri_t uri_get = { .uri = "/", .method = HTTP_GET, .handler = web_handler };
    ok &= register_uri_handler_checked(server, &uri_get);

    httpd_uri_t uri_css = { .uri = "/style.css", .method = HTTP_GET, .handler = css_handler };
    ok &= register_uri_handler_checked(server, &uri_css);

    httpd_uri_t uri_js = { .uri = "/script.js", .method = HTTP_GET, .handler = js_handler };
    ok &= register_uri_handler_checked(server, &uri_js);

    REGISTER_API_ROUTE_BOTH(server, "/status", HTTP_GET, api_status_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/lqi", HTTP_GET, api_lqi_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/health", HTTP_GET, api_health_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/permit_join", HTTP_POST, api_permit_join_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/control", HTTP_POST, api_control_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/delete", HTTP_POST, api_delete_device_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/rename", HTTP_POST, api_rename_device_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/wifi/scan", HTTP_GET, api_wifi_scan_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/settings/wifi", HTTP_POST, api_wifi_save_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/settings/ap", HTTP_GET, api_ap_settings_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/reboot", HTTP_POST, api_reboot_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/factory_reset", HTTP_POST, api_factory_reset_handler, usecases, ok);
    REGISTER_API_ROUTE_BOTH(server, "/jobs", HTTP_POST, api_jobs_submit_handler, usecases, ok);

    REGISTER_API_ROUTE_BOTH(server, "/jobs/*", HTTP_GET, api_jobs_get_handler, usecases, ok);

    /* Newer than the /api aliases, so only under /api/v1. */
    ok &= register_guarded(server, "/api/v1/firmware", HTTP_GET, api_firmware_info_handler, usecases, web_auth);
    ok &= register_guarded(server, "/api/v1/firmware", HTTP_POST, api_firmware_upload_handler, usecases, web_auth);

    ok &= register_guarded(server, "/api/v1/settings/led", HTTP_GET, api_led_settings_handler, usecases, web_auth);
    ok &= register_guarded(server, "/api/v1/settings/led", HTTP_POST, api_led_save_handler, usecases, web_auth);

    ok &= register_guarded(server, "/api/v1/settings/mqtt", HTTP_GET, api_mqtt_settings_handler, usecases, web_auth);
    ok &= register_guarded(server, "/api/v1/settings/mqtt", HTTP_POST, api_mqtt_save_handler, usecases, web_auth);

    /* Open to everyone: these are how a visitor signs in. The last two check the session themselves. */
    const httpd_uri_t auth_routes[] = {
        {.uri = "/api/v1/auth/status", .method = HTTP_GET, .handler = web_auth_status_handler, .user_ctx = web_auth},
        {.uri = "/api/v1/auth/setup", .method = HTTP_POST, .handler = web_auth_setup_handler, .user_ctx = web_auth},
        {.uri = "/api/v1/auth/login", .method = HTTP_POST, .handler = web_auth_login_handler, .user_ctx = web_auth},
        {.uri = "/api/v1/auth/password", .method = HTTP_POST, .handler = web_auth_password_handler, .user_ctx = web_auth},
        {.uri = "/api/v1/auth/logout", .method = HTTP_POST, .handler = web_auth_logout_handler, .user_ctx = web_auth},
    };
    for (size_t i = 0; i < sizeof(auth_routes) / sizeof(auth_routes[0]); i++) {
        ok &= register_uri_handler_checked(server, &auth_routes[i]);
    }

    guarded_route_t *ws_route = add_guarded_route(web_auth, NULL, ws_manager);
    if (!ws_route) {
        return false;
    }
    httpd_uri_t uri_ws = {
        .uri = "/ws",
        .method = HTTP_GET,
        .handler = ws_handler_route,
        .user_ctx = ws_route,
        .is_websocket = true,
#if CONFIG_HTTPD_WS_POST_HANDSHAKE_CB_SUPPORT
        /* ESP-IDF releases with this option no longer call .handler for the handshake itself. */
        .ws_post_handshake_cb = ws_handler_route,
#endif
    };
    ok &= register_uri_handler_checked(server, &uri_ws);

    httpd_uri_t uri_favicon = { .uri = "/favicon.ico", .method = HTTP_GET, .handler = favicon_handler };
    ok &= register_uri_handler_checked(server, &uri_favicon);

    return ok;
}
