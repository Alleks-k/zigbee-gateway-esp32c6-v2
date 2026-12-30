#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "gateway_config_types.h"
#include "gateway_status.h"

#define CONFIG_SERVICE_SCHEMA_VERSION_CURRENT 1

typedef gateway_factory_reset_report_t config_service_factory_reset_report_t;

gateway_status_t config_service_init_or_migrate(void);
gateway_status_t config_service_get_schema_version(int32_t *out_version);

gateway_status_t config_service_validate_wifi_credentials(const char *ssid, const char *password);
gateway_status_t config_service_save_wifi_credentials(const char *ssid, const char *password);
gateway_status_t config_service_load_wifi_credentials(char *ssid, size_t ssid_size,
                                                      char *password, size_t password_size,
                                                      bool *loaded_from_storage);
/* Opaque record owned by gateway_web_auth. A missing record is success with *found == false. */
gateway_status_t config_service_load_web_auth(void *out, size_t out_size, size_t *out_len, bool *found);
gateway_status_t config_service_save_web_auth(const void *record, size_t len);
gateway_status_t config_service_clear_web_auth(void);
/* Generated password of the fallback access point. Survives a factory reset. */
gateway_status_t config_service_load_ap_password(char *out, size_t out_size, bool *found);
gateway_status_t config_service_save_ap_password(const char *password);
/* The password in use now: the generated one or a local override. Set once at boot, before the web server starts. */
void config_service_set_active_ap_password(const char *password);
gateway_status_t config_service_get_active_ap_password(char *out, size_t out_size);
/* From any task. Dim until something else was saved. */
gateway_led_brightness_t config_service_get_led_brightness(void);
/* Applies at once and is saved. After an error the old value stays. */
gateway_status_t config_service_set_led_brightness(gateway_led_brightness_t brightness);
/* Without a usable record: turned off, default port, the rest empty. The password is included. */
gateway_status_t config_service_get_mqtt_settings(gateway_mqtt_settings_t *out);
/*
 * keep_password: settings->password is not looked at and the saved one stays. INVALID_STATE if the address or the
 * user name changes as well: the saved password must not go to another server.
 */
gateway_status_t config_service_set_mqtt_settings(const gateway_mqtt_settings_t *settings, bool keep_password);
/* Clears Wi-Fi, the web password, MQTT, devices and Zigbee data. Web password and MQTT errors are reported as wifi_err. */
gateway_status_t config_service_factory_reset(void);
gateway_status_t config_service_get_last_factory_reset_report(config_service_factory_reset_report_t *out_report);
