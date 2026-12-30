#include "config_repository.h"

#include "storage_kv.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>

static const char *NVS_NAMESPACE = "storage";
static const char *KEY_WEB_AUTH = "web_auth";
static const char *KEY_AP_PASSWORD = "ap_pass";
static const char *KEY_LED_BRIGHTNESS = "led_level";
static const char *KEY_MQTT = "mqtt";
static SemaphoreHandle_t s_config_mutex = NULL;

static esp_err_t config_lock(void)
{
    if (s_config_mutex == NULL) {
        s_config_mutex = xSemaphoreCreateMutex();
        if (s_config_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    xSemaphoreTake(s_config_mutex, portMAX_DELAY);
    return ESP_OK;
}

static void config_unlock(void)
{
    if (s_config_mutex != NULL) {
        xSemaphoreGive(s_config_mutex);
    }
}

static esp_err_t erase_wifi_keys_locked(void)
{
    storage_kv_handle_t handle = NULL;
    esp_err_t err = storage_kv_open_readwrite(NVS_NAMESPACE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = storage_kv_erase_key(handle, "wifi_ssid", NULL);
    if (err == ESP_OK) {
        err = storage_kv_erase_key(handle, "wifi_pass", NULL);
    }
    if (err == ESP_OK) {
        err = storage_kv_commit(handle);
    }
    storage_kv_close(handle);
    return err;
}

esp_err_t config_repository_load_wifi_credentials(char *ssid, size_t ssid_size,
                                                  char *password, size_t password_size,
                                                  bool *loaded)
{
    if (!ssid || !password || !loaded || ssid_size < 2 || password_size < 2) {
        return ESP_ERR_INVALID_ARG;
    }

    *loaded = false;
    ssid[0] = '\0';
    password[0] = '\0';

    esp_err_t err = config_lock();
    if (err != ESP_OK) {
        return err;
    }

    storage_kv_handle_t handle = NULL;
    err = storage_kv_open_readonly(NVS_NAMESPACE, &handle);
    if (err == ESP_OK) {
        bool ssid_found = false;
        bool pass_found = false;
        esp_err_t ssid_err = storage_kv_get_str(handle, "wifi_ssid", ssid, ssid_size, &ssid_found);
        esp_err_t pass_err = storage_kv_get_str(handle, "wifi_pass", password, password_size, &pass_found);
        if (ssid_err == ESP_OK && pass_err == ESP_OK && ssid_found && pass_found) {
            *loaded = true;
        }
        storage_kv_close(handle);
        err = ESP_OK;
    } else if (err == ESP_ERR_NOT_FOUND) {
        err = ESP_OK;
    }

    config_unlock();
    return err;
}

esp_err_t config_repository_save_wifi_credentials(const char *ssid, const char *password)
{
    if (!ssid || !password) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = config_lock();
    if (err != ESP_OK) {
        return err;
    }

    storage_kv_handle_t handle = NULL;
    err = storage_kv_open_readwrite(NVS_NAMESPACE, &handle);
    if (err == ESP_OK) {
        err = storage_kv_set_str(handle, "wifi_ssid", ssid);
        if (err == ESP_OK) {
            err = storage_kv_set_str(handle, "wifi_pass", password);
        }
        if (err == ESP_OK) {
            err = storage_kv_commit(handle);
        }
        storage_kv_close(handle);
    }

    config_unlock();
    return err;
}

esp_err_t config_repository_clear_wifi_credentials(void)
{
    esp_err_t err = config_lock();
    if (err != ESP_OK) {
        return err;
    }

    err = erase_wifi_keys_locked();
    config_unlock();
    return err;
}

static esp_err_t load_blob(const char *key, void *out, size_t out_size, size_t *out_len, bool *found)
{
    if (!out || out_size == 0 || !out_len || !found) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_len = 0;
    *found = false;

    esp_err_t err = config_lock();
    if (err != ESP_OK) {
        return err;
    }

    storage_kv_handle_t handle = NULL;
    err = storage_kv_open_readonly(NVS_NAMESPACE, &handle);
    if (err == ESP_OK) {
        err = storage_kv_get_blob(handle, key, out, out_size, out_len, found);
        storage_kv_close(handle);
    } else if (err == ESP_ERR_NOT_FOUND) {
        err = ESP_OK;
    }

    config_unlock();
    return err;
}

static esp_err_t save_blob(const char *key, const void *record, size_t len)
{
    if (!record || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = config_lock();
    if (err != ESP_OK) {
        return err;
    }

    storage_kv_handle_t handle = NULL;
    err = storage_kv_open_readwrite(NVS_NAMESPACE, &handle);
    if (err == ESP_OK) {
        err = storage_kv_set_blob(handle, key, record, len);
        if (err == ESP_OK) {
            err = storage_kv_commit(handle);
        }
        storage_kv_close(handle);
    }

    config_unlock();
    return err;
}

esp_err_t config_repository_load_web_auth(void *out, size_t out_size, size_t *out_len, bool *found)
{
    return load_blob(KEY_WEB_AUTH, out, out_size, out_len, found);
}

esp_err_t config_repository_save_web_auth(const void *record, size_t len)
{
    return save_blob(KEY_WEB_AUTH, record, len);
}

esp_err_t config_repository_load_ap_password(char *out, size_t out_size, bool *found)
{
    size_t len = 0;
    esp_err_t err = load_blob(KEY_AP_PASSWORD, out, out_size, &len, found);
    if (err == ESP_OK && *found && (len < 8 + 1 || out[len - 1] != '\0')) {
        /* WPA2 needs at least 8 characters. A malformed record never becomes readable, so let the caller replace it. */
        *found = false;
    }
    return err;
}

esp_err_t config_repository_save_ap_password(const char *password)
{
    if (!password) {
        return ESP_ERR_INVALID_ARG;
    }
    return save_blob(KEY_AP_PASSWORD, password, strlen(password) + 1);
}

esp_err_t config_repository_load_led_brightness(uint8_t *out, bool *found)
{
    size_t len = 0;
    return load_blob(KEY_LED_BRIGHTNESS, out, sizeof(*out), &len, found);
}

esp_err_t config_repository_save_led_brightness(uint8_t value)
{
    return save_blob(KEY_LED_BRIGHTNESS, &value, sizeof(value));
}

static esp_err_t erase_blob(const char *key)
{
    esp_err_t err = config_lock();
    if (err != ESP_OK) {
        return err;
    }

    storage_kv_handle_t handle = NULL;
    err = storage_kv_open_readwrite(NVS_NAMESPACE, &handle);
    if (err == ESP_OK) {
        err = storage_kv_erase_key(handle, key, NULL);
        if (err == ESP_OK) {
            err = storage_kv_commit(handle);
        }
        storage_kv_close(handle);
    }

    config_unlock();
    return err;
}

esp_err_t config_repository_clear_web_auth(void)
{
    return erase_blob(KEY_WEB_AUTH);
}

esp_err_t config_repository_load_mqtt_settings(gateway_mqtt_settings_t *out, bool *found)
{
    size_t len = 0;
    esp_err_t err = load_blob(KEY_MQTT, out, sizeof(*out), &len, found);
    if (err == ESP_OK && *found && len != sizeof(*out)) {
        *found = false;
    }
    return err;
}

esp_err_t config_repository_save_mqtt_settings(const gateway_mqtt_settings_t *settings)
{
    return save_blob(KEY_MQTT, settings, sizeof(*settings));
}

esp_err_t config_repository_clear_mqtt_settings(void)
{
    return erase_blob(KEY_MQTT);
}
