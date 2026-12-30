#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "gateway_config_types.h"

esp_err_t config_repository_load_wifi_credentials(char *ssid, size_t ssid_size,
                                                  char *password, size_t password_size,
                                                  bool *loaded);
esp_err_t config_repository_save_wifi_credentials(const char *ssid, const char *password);
esp_err_t config_repository_clear_wifi_credentials(void);

/* Opaque record of the web password hash; the owner of the format is gateway_web_auth. */
esp_err_t config_repository_load_web_auth(void *out, size_t out_size, size_t *out_len, bool *found);
esp_err_t config_repository_save_web_auth(const void *record, size_t len);
esp_err_t config_repository_clear_web_auth(void);

/* Survives a factory reset. A missing password is success with *found == false. */
esp_err_t config_repository_load_ap_password(char *out, size_t out_size, bool *found);
esp_err_t config_repository_save_ap_password(const char *password);
/* Survives a factory reset. */
esp_err_t config_repository_load_led_brightness(uint8_t *out, bool *found);
esp_err_t config_repository_save_led_brightness(uint8_t value);
/* A record that is too short is success with *found == false; one that is too long is an error. */
esp_err_t config_repository_load_mqtt_settings(gateway_mqtt_settings_t *out, bool *found);
esp_err_t config_repository_save_mqtt_settings(const gateway_mqtt_settings_t *settings);
esp_err_t config_repository_clear_mqtt_settings(void);
