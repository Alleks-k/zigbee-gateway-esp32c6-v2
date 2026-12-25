#include "http_static.h"
#include "esp_log.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "HTTP_STATIC";
/* Keep a small, bounded RAM footprint while streaming static files. */
#define HTTP_FILE_CHUNK_SIZE 4096

static char *alloc_chunk_buffer(size_t *out_size)
{
    static const size_t candidates[] = {HTTP_FILE_CHUNK_SIZE, 2048, 1024, 512};
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        size_t chunk = candidates[i];
        char *buf = (char *)malloc(chunk);
        if (buf) {
            *out_size = chunk;
            return buf;
        }
    }
    *out_size = 0;
    return NULL;
}

static esp_err_t serve_spiffs_file(httpd_req_t *req, const char *filepath, const char *content_type)
{
    FILE *f = fopen(filepath, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s", filepath);
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "File not found");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, content_type);
    /* Files in the image have no modification time, so a browser could not tell an updated page from a cached one. */
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    size_t chunk_size = 0;
    char *buf = alloc_chunk_buffer(&chunk_size);
    if (!buf) {
        fclose(f);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
        return ESP_ERR_NO_MEM;
    }
    if (chunk_size != HTTP_FILE_CHUNK_SIZE) {
        ESP_LOGW(TAG, "Low memory: fallback chunk size %u bytes for %s", (unsigned)chunk_size, filepath);
    }

    size_t len = 0;
    while ((len = fread(buf, 1, chunk_size, f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, len) != ESP_OK) {
            free(buf);
            fclose(f);
            httpd_resp_sendstr_chunk(req, NULL);
            return ESP_FAIL;
        }
    }

    if (ferror(f)) {
        ESP_LOGE(TAG, "Read error while streaming %s", filepath);
        free(buf);
        fclose(f);
        httpd_resp_sendstr_chunk(req, NULL);
        return ESP_FAIL;
    }

    free(buf);
    fclose(f);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

esp_err_t web_handler(httpd_req_t *req)
{
    return serve_spiffs_file(req, "/www/index.html", "text/html; charset=utf-8");
}

esp_err_t css_handler(httpd_req_t *req)
{
    return serve_spiffs_file(req, "/www/style.css", "text/css");
}

esp_err_t js_handler(httpd_req_t *req)
{
    return serve_spiffs_file(req, "/www/script.js", "application/javascript");
}

esp_err_t favicon_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}
