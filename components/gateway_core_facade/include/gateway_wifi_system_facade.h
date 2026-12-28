#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "gateway_firmware_types.h"
#include "gateway_runtime_types.h"

typedef enum {
    GATEWAY_CORE_WIFI_LINK_UNKNOWN = 0,
    GATEWAY_CORE_WIFI_LINK_GOOD,
    GATEWAY_CORE_WIFI_LINK_WARN,
    GATEWAY_CORE_WIFI_LINK_BAD,
} gateway_core_wifi_link_quality_t;

typedef struct {
    esp_err_t wifi_err;
    esp_err_t devices_err;
    esp_err_t zigbee_storage_err;
    esp_err_t zigbee_fct_err;
} gateway_core_factory_reset_report_t;

typedef struct {
    uint64_t uptime_ms;
    uint32_t heap_free;
    uint32_t heap_min;
    uint32_t heap_largest_block;
    int32_t main_stack_hwm_bytes;
    int32_t httpd_stack_hwm_bytes;
    bool has_temperature_c;
    float temperature_c;
    bool has_wifi_rssi;
    int32_t wifi_rssi;
    bool has_wifi_ip;
    char wifi_ip[20];
    gateway_core_wifi_link_quality_t wifi_link_quality;
} gateway_core_telemetry_t;

typedef struct {
    struct gateway_state_store *gateway_state_handle;
    struct wifi_service *wifi_service_handle;
    struct system_service *system_service_handle;
} gateway_wifi_system_init_params_t;

typedef struct gateway_wifi_system gateway_wifi_system_t;
typedef gateway_wifi_system_t *gateway_wifi_system_handle_t;

esp_err_t gateway_wifi_system_create(const gateway_wifi_system_init_params_t *params,
                                     gateway_wifi_system_handle_t *out_handle);
void gateway_wifi_system_destroy(gateway_wifi_system_handle_t handle);

esp_err_t gateway_wifi_system_save_credentials(gateway_wifi_system_handle_t handle, const char *ssid, const char *password);
/* Password of the gateway's own fallback access point. */
esp_err_t gateway_wifi_system_get_ap_password(char *out, size_t out_size);
gateway_led_brightness_t gateway_wifi_system_get_led_brightness(void);
esp_err_t gateway_wifi_system_set_led_brightness(gateway_led_brightness_t brightness);
esp_err_t gateway_wifi_system_schedule_reboot(gateway_wifi_system_handle_t handle, uint32_t delay_ms);
esp_err_t gateway_wifi_system_factory_reset_and_reboot(gateway_wifi_system_handle_t handle, uint32_t reboot_delay_ms);

esp_err_t gateway_wifi_system_get_firmware_info(gateway_wifi_system_handle_t handle, gateway_firmware_info_t *out);
/* See firmware_update.h. Only from the HTTP server task. */
gateway_firmware_result_t gateway_wifi_system_firmware_begin(gateway_wifi_system_handle_t handle, size_t size);
gateway_firmware_result_t gateway_wifi_system_firmware_write(gateway_wifi_system_handle_t handle, const uint8_t *data,
                                                             size_t len);
gateway_firmware_result_t gateway_wifi_system_firmware_finish_and_reboot(gateway_wifi_system_handle_t handle,
                                                                         uint32_t reboot_delay_ms);
void gateway_wifi_system_firmware_abort(gateway_wifi_system_handle_t handle);
/* From any task. */
bool gateway_wifi_system_firmware_in_progress(gateway_wifi_system_handle_t handle);

esp_err_t gateway_wifi_system_scan(gateway_wifi_system_handle_t handle, wifi_ap_info_t **out_list, size_t *out_count);
void gateway_wifi_system_scan_free(gateway_wifi_system_handle_t handle, wifi_ap_info_t *list);

esp_err_t gateway_wifi_system_get_factory_reset_report(gateway_wifi_system_handle_t handle,
                                                       gateway_core_factory_reset_report_t *out_report);
esp_err_t gateway_wifi_system_collect_telemetry(gateway_wifi_system_handle_t handle, gateway_core_telemetry_t *out);
esp_err_t gateway_wifi_system_get_network_state(gateway_wifi_system_handle_t handle, gateway_network_state_t *out_state);
esp_err_t gateway_wifi_system_get_wifi_state(gateway_wifi_system_handle_t handle, gateway_wifi_state_t *out_state);
esp_err_t gateway_wifi_system_get_schema_version(gateway_wifi_system_handle_t handle, int32_t *out_version);
