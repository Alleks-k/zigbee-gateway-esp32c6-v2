#include "api_handlers.h"
#include "api_usecases_internal.h"
#include "cJSON.h"
#include "esp_log.h"
#include "http_error.h"

#include <stdlib.h>
#include <string.h>

static const char *TAG = "API_FIRMWARE";

/* One flash sector: each write erases exactly the sector it fills. */
#define PART_SIZE 4096
/* The server waits 5 seconds for data each time. */
#define MAX_SILENT_WAITS 3
/* A refused body up to this size is still read, so that the client gets the answer and not a reset connection. */
#define MAX_REFUSED_BODY (4 * 1024 * 1024)

/* On success the server reads the rest of the body, on failure it closes the connection. */
static esp_err_t after_refusal(const httpd_req_t *req, esp_err_t sent)
{
    return req->content_len > MAX_REFUSED_BODY ? ESP_FAIL : sent;
}

static esp_err_t send_result(httpd_req_t *req, gateway_firmware_result_t result)
{
    ESP_LOGW(TAG, "Update refused: %d", (int)result);
    switch (result) {
    case GATEWAY_FIRMWARE_TOO_LARGE:
        return http_error_send(req, 413, "firmware_too_large", "The file does not fit");
    case GATEWAY_FIRMWARE_WRONG_IMAGE:
        return http_error_send(req, 400, "firmware_wrong_image", "This is not a firmware of this gateway");
    case GATEWAY_FIRMWARE_DAMAGED:
        return http_error_send(req, 400, "firmware_damaged", "The file is damaged or incomplete");
    case GATEWAY_FIRMWARE_ON_TRIAL:
        return http_error_send(req, 409, "firmware_on_trial", "The running firmware is still being checked");
    case GATEWAY_FIRMWARE_NEEDS_WIFI:
        return http_error_send(req, 409, "firmware_needs_wifi", "Connect the gateway to Wi-Fi first");
    case GATEWAY_FIRMWARE_RESTARTING:
        return http_error_send(req, 409, "firmware_restarting", "An update is already installed");
    case GATEWAY_FIRMWARE_OK:
    case GATEWAY_FIRMWARE_FAILED:
    default:
        return http_error_send(req, 500, "firmware_failed", "Failed to write the firmware");
    }
}

/* Returns the number of bytes read, less than wanted only when the client stopped sending. */
static size_t receive_part(httpd_req_t *req, uint8_t *buf, size_t wanted)
{
    size_t used = 0;
    int silent_waits = 0;
    while (used < wanted) {
        int got = httpd_req_recv(req, (char *)buf + used, wanted - used);
        if (got > 0) {
            used += (size_t)got;
            silent_waits = 0;
        } else if (got != HTTPD_SOCK_ERR_TIMEOUT || ++silent_waits >= MAX_SILENT_WAITS) {
            break;
        }
    }
    return used;
}

esp_err_t api_firmware_upload_handler(httpd_req_t *req)
{
    api_usecases_handle_t usecases = (api_usecases_handle_t)req->user_ctx;
    if (api_usecases_require_wifi_system(usecases) != ESP_OK) {
        return http_error_send_esp(req, ESP_ERR_INVALID_STATE, "Update is not available");
    }
    gateway_wifi_system_handle_t system = usecases->wifi_system;

    /* Another site cannot make a browser send this type without asking the gateway first. */
    char type[32] = {0};
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strcmp(type, "application/octet-stream") != 0) {
        return after_refusal(
            req, http_error_send(req, 415, "unsupported_media_type", "Expected application/octet-stream"));
    }

    gateway_firmware_result_t result = gateway_wifi_system_firmware_begin(system, req->content_len);
    if (result != GATEWAY_FIRMWARE_OK) {
        return after_refusal(req, send_result(req, result));
    }

    uint8_t *buf = malloc(PART_SIZE);
    if (!buf) {
        gateway_wifi_system_firmware_abort(system);
        return http_error_send_esp(req, ESP_ERR_NO_MEM, "Out of memory");
    }
    ESP_LOGI(TAG, "Receiving a new firmware: %u bytes", (unsigned)req->content_len);
    for (size_t left = req->content_len; left > 0 && result == GATEWAY_FIRMWARE_OK;) {
        size_t wanted = left < PART_SIZE ? left : PART_SIZE;
        if (receive_part(req, buf, wanted) != wanted) {
            ESP_LOGW(TAG, "Upload interrupted, %u bytes missing", (unsigned)left);
            gateway_wifi_system_firmware_abort(system);
            free(buf);
            return ESP_FAIL;
        }
        result = gateway_wifi_system_firmware_write(system, buf, wanted);
        left -= wanted;
    }
    free(buf);

    if (result == GATEWAY_FIRMWARE_OK) {
        result = gateway_wifi_system_firmware_finish_and_reboot(system, 1000);
    }
    return result == GATEWAY_FIRMWARE_OK ? http_success_send(req, "Update installed. Restarting...")
                                         : send_result(req, result);
}

esp_err_t api_firmware_info_handler(httpd_req_t *req)
{
    api_usecases_handle_t usecases = (api_usecases_handle_t)req->user_ctx;
    gateway_firmware_info_t info;
    esp_err_t err = api_usecases_require_wifi_system(usecases);
    if (err == ESP_OK) {
        err = gateway_wifi_system_get_firmware_info(usecases->wifi_system, &info);
    }
    if (err != ESP_OK) {
        return http_error_send_esp(req, err, "Firmware information is not available");
    }

    cJSON *root = cJSON_CreateObject();
    bool ok = root && cJSON_AddStringToObject(root, "version", info.version) &&
              cJSON_AddBoolToObject(root, "on_trial", info.on_trial) &&
              cJSON_AddBoolToObject(root, "returned", info.returned) &&
              cJSON_AddStringToObject(root, "returned_from_version", info.returned_from_version);
    char *json = ok ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    if (!json) {
        return http_error_send_esp(req, ESP_ERR_NO_MEM, "Out of memory");
    }
    err = http_success_send_data_json(req, json);
    cJSON_free(json);
    return err;
}
