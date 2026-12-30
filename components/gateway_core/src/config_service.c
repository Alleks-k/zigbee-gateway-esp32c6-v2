#include "config_service.h"
#include "gateway_config_types.h"
#include "gateway_persistence_adapter.h"
#include <stdatomic.h>
#include <string.h>

static char s_active_ap_password[64];
static _Atomic uint8_t s_led_brightness = GATEWAY_LED_BRIGHTNESS_DIM;
static config_service_factory_reset_report_t s_last_factory_reset_report = {
    .wifi_err = GATEWAY_STATUS_INVALID_STATE,
    .devices_err = GATEWAY_STATUS_INVALID_STATE,
    .zigbee_storage_err = GATEWAY_STATUS_INVALID_STATE,
    .zigbee_fct_err = GATEWAY_STATUS_INVALID_STATE,
};

static gateway_status_t config_schema_get_effective_version(int32_t *out_version)
{
    if (!out_version) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    bool found = false;
    int32_t version = 0;
    gateway_status_t status = gateway_persistence_schema_get_version(&version, &found);
    if (status != GATEWAY_STATUS_OK) {
        return status;
    }

    *out_version = found ? version : 0;
    return GATEWAY_STATUS_OK;
}

static gateway_status_t config_schema_migrate_v0_to_v1(void)
{
    // v0 schema is key-compatible; v1 only introduces explicit schema version key.
    return GATEWAY_STATUS_OK;
}

/* The LED is no reason to stop the start: without a usable record it stays dim. */
static void load_led_brightness(void)
{
    uint8_t value = 0;
    bool found = false;
    if (gateway_persistence_config_load_led_brightness(&value, &found) == GATEWAY_STATUS_OK && found &&
        value <= GATEWAY_LED_BRIGHTNESS_BRIGHT) {
        atomic_store(&s_led_brightness, value);
    }
}

gateway_led_brightness_t config_service_get_led_brightness(void)
{
    return (gateway_led_brightness_t)atomic_load(&s_led_brightness);
}

gateway_status_t config_service_set_led_brightness(gateway_led_brightness_t brightness)
{
    if (brightness != GATEWAY_LED_BRIGHTNESS_OFF && brightness != GATEWAY_LED_BRIGHTNESS_DIM &&
        brightness != GATEWAY_LED_BRIGHTNESS_BRIGHT) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    gateway_status_t status = gateway_persistence_config_save_led_brightness((uint8_t)brightness);
    if (status == GATEWAY_STATUS_OK) {
        atomic_store(&s_led_brightness, (uint8_t)brightness);
    }
    return status;
}

static bool is_mqtt_host(const char *host)
{
    return host[strspn(host, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-_")] == '\0';
}

static bool mqtt_settings_valid(const gateway_mqtt_settings_t *settings)
{
    return memchr(settings->host, '\0', sizeof(settings->host)) &&
           memchr(settings->username, '\0', sizeof(settings->username)) &&
           memchr(settings->password, '\0', sizeof(settings->password)) && is_mqtt_host(settings->host) &&
           settings->port != 0 && (settings->host[0] != '\0' || !settings->enabled);
}

gateway_status_t config_service_get_mqtt_settings(gateway_mqtt_settings_t *out)
{
    if (!out) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    bool found = false;
    gateway_status_t status = gateway_persistence_config_load_mqtt_settings(out, &found);
    if (status != GATEWAY_STATUS_OK || !found || !mqtt_settings_valid(out)) {
        memset(out, 0, sizeof(*out));
        out->port = GATEWAY_MQTT_DEFAULT_PORT;
    }
    return status;
}

gateway_status_t config_service_set_mqtt_settings(const gateway_mqtt_settings_t *settings, bool keep_password)
{
    if (!settings) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    gateway_mqtt_settings_t next = *settings;
    if (keep_password) {
        next.password[0] = '\0';
    }
    if (!mqtt_settings_valid(&next)) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    if (next.host[0] == '\0') {
        next.username[0] = '\0';
    }
    if (next.username[0] == '\0') {
        next.password[0] = '\0';
    } else if (keep_password) {
        gateway_mqtt_settings_t saved;
        gateway_status_t status = config_service_get_mqtt_settings(&saved);
        if (status != GATEWAY_STATUS_OK) {
            return status;
        }
        bool same_login = strcmp(next.host, saved.host) == 0 && next.port == saved.port &&
                          strcmp(next.username, saved.username) == 0;
        if (saved.password[0] != '\0' && !same_login) {
            return GATEWAY_STATUS_INVALID_STATE;
        }
        memcpy(next.password, saved.password, sizeof(next.password));
    }
    return gateway_persistence_config_save_mqtt_settings(&next);
}

gateway_status_t config_service_init_or_migrate(void)
{
    gateway_status_t status = gateway_persistence_schema_init();
    if (status != GATEWAY_STATUS_OK) {
        return status;
    }

    int32_t version = 0;
    status = config_schema_get_effective_version(&version);
    if (status != GATEWAY_STATUS_OK) {
        return status;
    }

    if (version > CONFIG_SERVICE_SCHEMA_VERSION_CURRENT) {
        return GATEWAY_STATUS_NOT_SUPPORTED;
    }

    while (version < CONFIG_SERVICE_SCHEMA_VERSION_CURRENT) {
        int32_t next_version = version;
        switch (version) {
        case 0:
            status = config_schema_migrate_v0_to_v1();
            next_version = 1;
            break;
        default:
            return GATEWAY_STATUS_NOT_SUPPORTED;
        }

        if (status != GATEWAY_STATUS_OK) {
            return status;
        }

        status = gateway_persistence_schema_set_version(next_version);
        if (status != GATEWAY_STATUS_OK) {
            return status;
        }

        version = next_version;
    }

    load_led_brightness();
    return GATEWAY_STATUS_OK;
}

gateway_status_t config_service_get_schema_version(int32_t *out_version)
{
    return config_schema_get_effective_version(out_version);
}

static bool is_hex(const char *text)
{
    return text[strspn(text, "0123456789abcdefABCDEF")] == '\0';
}

gateway_status_t config_service_validate_wifi_credentials(const char *ssid, const char *password)
{
    if (!ssid || !password) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    size_t ssid_len = strlen(ssid);
    size_t pass_len = strlen(password);
    if (ssid_len == 0 || ssid_len > GATEWAY_WIFI_SSID_MAX_LEN) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    if (pass_len < 8 || pass_len > GATEWAY_WIFI_PASSWORD_MAX_LEN) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    /* A text password has up to 63 characters; 64 mean the network key itself, written in hex. */
    if (pass_len == GATEWAY_WIFI_PASSWORD_MAX_LEN && !is_hex(password)) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    return GATEWAY_STATUS_OK;
}

gateway_status_t config_service_save_wifi_credentials(const char *ssid, const char *password)
{
    gateway_status_t status = config_service_validate_wifi_credentials(ssid, password);
    if (status != GATEWAY_STATUS_OK) {
        return status;
    }

    return gateway_persistence_config_save_wifi_credentials(ssid, password);
}

gateway_status_t config_service_load_wifi_credentials(char *ssid, size_t ssid_size,
                                                      char *password, size_t password_size,
                                                      bool *loaded_from_storage)
{
    if (!ssid || !password || !loaded_from_storage || ssid_size < 2 || password_size < 2) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    *loaded_from_storage = false;
    ssid[0] = '\0';
    password[0] = '\0';

    gateway_status_t status = gateway_persistence_config_load_wifi_credentials(
        ssid, ssid_size, password, password_size, loaded_from_storage);
    if (status != GATEWAY_STATUS_OK || !(*loaded_from_storage)) {
        return status;
    }

    status = config_service_validate_wifi_credentials(ssid, password);
    if (status != GATEWAY_STATUS_OK) {
        ssid[0] = '\0';
        password[0] = '\0';
        *loaded_from_storage = false;
        return GATEWAY_STATUS_OK;
    }

    return GATEWAY_STATUS_OK;
}

gateway_status_t config_service_load_web_auth(void *out, size_t out_size, size_t *out_len, bool *found)
{
    return gateway_persistence_config_load_web_auth(out, out_size, out_len, found);
}

gateway_status_t config_service_save_web_auth(const void *record, size_t len)
{
    return gateway_persistence_config_save_web_auth(record, len);
}

gateway_status_t config_service_clear_web_auth(void)
{
    return gateway_persistence_config_clear_web_auth();
}

gateway_status_t config_service_load_ap_password(char *out, size_t out_size, bool *found)
{
    return gateway_persistence_config_load_ap_password(out, out_size, found);
}

gateway_status_t config_service_save_ap_password(const char *password)
{
    return gateway_persistence_config_save_ap_password(password);
}

void config_service_set_active_ap_password(const char *password)
{
    s_active_ap_password[0] = '\0';
    if (password && strlen(password) < sizeof(s_active_ap_password)) {
        memcpy(s_active_ap_password, password, strlen(password) + 1);
    }
}

gateway_status_t config_service_get_active_ap_password(char *out, size_t out_size)
{
    size_t len = strlen(s_active_ap_password);
    if (!out || out_size <= len) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    if (len == 0) {
        return GATEWAY_STATUS_NOT_FOUND;
    }
    memcpy(out, s_active_ap_password, len + 1);
    return GATEWAY_STATUS_OK;
}

gateway_status_t config_service_factory_reset(void)
{
    /* Slow partition erases first: the device list may be saved again while they run. */
    gateway_status_t zb_storage_status = gateway_persistence_partitions_erase_zigbee_storage();
    gateway_status_t zb_fct_status = gateway_persistence_partitions_erase_zigbee_factory();
    gateway_status_t wifi_status = gateway_persistence_config_clear_wifi_credentials();
    gateway_status_t web_auth_status = gateway_persistence_config_clear_web_auth();
    gateway_status_t mqtt_status = gateway_persistence_config_clear_mqtt_settings();
    if (wifi_status == GATEWAY_STATUS_OK) {
        wifi_status = web_auth_status;
    }
    if (wifi_status == GATEWAY_STATUS_OK) {
        wifi_status = mqtt_status;
    }
    gateway_status_t devices_status = gateway_persistence_devices_clear();

    s_last_factory_reset_report.wifi_err = wifi_status;
    s_last_factory_reset_report.devices_err = devices_status;
    s_last_factory_reset_report.zigbee_storage_err = zb_storage_status;
    s_last_factory_reset_report.zigbee_fct_err = zb_fct_status;

    if (wifi_status != GATEWAY_STATUS_OK) {
        return wifi_status;
    }
    if (devices_status != GATEWAY_STATUS_OK) {
        return devices_status;
    }
    if (zb_storage_status != GATEWAY_STATUS_OK && zb_storage_status != GATEWAY_STATUS_NOT_FOUND) {
        return zb_storage_status;
    }
    if (zb_fct_status != GATEWAY_STATUS_OK && zb_fct_status != GATEWAY_STATUS_NOT_FOUND) {
        return zb_fct_status;
    }
    return GATEWAY_STATUS_OK;
}

gateway_status_t config_service_get_last_factory_reset_report(config_service_factory_reset_report_t *out_report)
{
    if (!out_report) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    *out_report = s_last_factory_reset_report;
    return GATEWAY_STATUS_OK;
}
