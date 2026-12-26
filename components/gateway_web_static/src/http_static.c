#include "http_static.h"
#include <stddef.h>
#include <stdint.h>

/* The page is part of the firmware image, so an update or a rollback always replaces both together. */
extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t style_css_start[] asm("_binary_style_css_start");
extern const uint8_t style_css_end[] asm("_binary_style_css_end");
extern const uint8_t script_js_start[] asm("_binary_script_js_start");
extern const uint8_t script_js_end[] asm("_binary_script_js_end");

static esp_err_t serve_embedded(httpd_req_t *req, const uint8_t *start, const uint8_t *end, const char *content_type)
{
    httpd_resp_set_type(req, content_type);
    /* Embedded files have no modification time, so a browser could not tell an updated page from a cached one. */
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)start, (ssize_t)(end - start));
}

esp_err_t web_handler(httpd_req_t *req)
{
    return serve_embedded(req, index_html_start, index_html_end, "text/html; charset=utf-8");
}

esp_err_t css_handler(httpd_req_t *req)
{
    return serve_embedded(req, style_css_start, style_css_end, "text/css");
}

esp_err_t js_handler(httpd_req_t *req)
{
    return serve_embedded(req, script_js_start, script_js_end, "application/javascript");
}

esp_err_t favicon_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}
