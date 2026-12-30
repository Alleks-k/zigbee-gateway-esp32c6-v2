#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "config_service.h"
#include "wifi_credential_field.h"
#include "config_repository.h"
#include "device_repository.h"
#include "storage_schema.h"
#include "storage_partitions.h"

typedef struct {
    esp_err_t schema_init_ret;
    esp_err_t schema_get_ret;
    esp_err_t schema_set_ret;
    int32_t schema_version;
    bool schema_found;
    int schema_set_calls;

    esp_err_t save_ret;
    int save_calls;
    char saved_ssid[GATEWAY_WIFI_SSID_MAX_LEN + 1];
    char saved_password[GATEWAY_WIFI_PASSWORD_MAX_LEN + 1];

    esp_err_t load_ret;
    bool load_found;
    char load_ssid[GATEWAY_WIFI_SSID_MAX_LEN + 1];
    char load_password[GATEWAY_WIFI_PASSWORD_MAX_LEN + 1];

    esp_err_t clear_wifi_ret;
    esp_err_t clear_web_auth_ret;
    esp_err_t clear_devices_ret;
    esp_err_t erase_zb_storage_ret;
    esp_err_t erase_zb_fct_ret;
} settings_stub_t;

static settings_stub_t g_stub;

static void reset_stub(void)
{
    memset(&g_stub, 0, sizeof(g_stub));
    g_stub.schema_init_ret = ESP_OK;
    g_stub.schema_get_ret = ESP_OK;
    g_stub.schema_set_ret = ESP_OK;
    g_stub.schema_version = CONFIG_SERVICE_SCHEMA_VERSION_CURRENT;
    g_stub.schema_found = true;
    g_stub.save_ret = ESP_OK;
    g_stub.load_ret = ESP_OK;
    g_stub.load_found = false;
    g_stub.clear_wifi_ret = ESP_OK;
    g_stub.clear_devices_ret = ESP_OK;
    g_stub.erase_zb_storage_ret = ESP_OK;
    g_stub.erase_zb_fct_ret = ESP_OK;
}

esp_err_t storage_schema_init(void)
{
    return g_stub.schema_init_ret;
}

esp_err_t storage_schema_get_version(int32_t *out_version, bool *out_found)
{
    if (!out_version || !out_found) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g_stub.schema_get_ret != ESP_OK) {
        return g_stub.schema_get_ret;
    }
    *out_version = g_stub.schema_version;
    *out_found = g_stub.schema_found;
    return ESP_OK;
}

esp_err_t storage_schema_set_version(int32_t version)
{
    g_stub.schema_set_calls++;
    g_stub.schema_version = version;
    g_stub.schema_found = true;
    if (g_stub.schema_set_ret != ESP_OK) {
        return g_stub.schema_set_ret;
    }
    return ESP_OK;
}

esp_err_t config_repository_load_wifi_credentials(char *ssid, size_t ssid_size,
                                                  char *password, size_t password_size,
                                                  bool *loaded)
{
    if (!ssid || !password || !loaded || ssid_size < 2 || password_size < 2) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g_stub.load_ret != ESP_OK) {
        return g_stub.load_ret;
    }

    ssid[0] = '\0';
    password[0] = '\0';
    if (g_stub.load_found) {
        strncpy(ssid, g_stub.load_ssid, ssid_size - 1);
        ssid[ssid_size - 1] = '\0';
        strncpy(password, g_stub.load_password, password_size - 1);
        password[password_size - 1] = '\0';
    }
    *loaded = g_stub.load_found;
    return ESP_OK;
}

esp_err_t config_repository_save_wifi_credentials(const char *ssid, const char *password)
{
    g_stub.save_calls++;
    if (ssid) {
        strncpy(g_stub.saved_ssid, ssid, sizeof(g_stub.saved_ssid) - 1);
        g_stub.saved_ssid[sizeof(g_stub.saved_ssid) - 1] = '\0';
    }
    if (password) {
        strncpy(g_stub.saved_password, password, sizeof(g_stub.saved_password) - 1);
        g_stub.saved_password[sizeof(g_stub.saved_password) - 1] = '\0';
    }
    return g_stub.save_ret;
}

esp_err_t device_repository_load(gateway_device_record_t *devices, size_t max_devices,
                                 int *device_count, bool *loaded)
{
    (void)devices;
    (void)max_devices;
    (void)device_count;
    (void)loaded;
    return ESP_ERR_NOT_FOUND;
}

esp_err_t device_repository_save(const gateway_device_record_t *devices, size_t max_devices,
                                 int device_count)
{
    (void)devices;
    (void)max_devices;
    (void)device_count;
    return ESP_ERR_NOT_FOUND;
}

esp_err_t config_repository_clear_wifi_credentials(void)
{
    return g_stub.clear_wifi_ret;
}

esp_err_t config_repository_load_web_auth(void *out, size_t out_size, size_t *out_len, bool *found)
{
    (void)out;
    (void)out_size;
    *out_len = 0;
    *found = false;
    return ESP_OK;
}

esp_err_t config_repository_save_web_auth(const void *record, size_t len)
{
    (void)record;
    (void)len;
    return ESP_OK;
}

esp_err_t config_repository_clear_web_auth(void)
{
    return g_stub.clear_web_auth_ret;
}

esp_err_t config_repository_load_ap_password(char *out, size_t out_size, bool *found)
{
    (void)out;
    (void)out_size;
    *found = false;
    return ESP_OK;
}

esp_err_t config_repository_save_ap_password(const char *password)
{
    (void)password;
    return ESP_OK;
}

static struct {
    esp_err_t ret;
    bool found;
    uint8_t value;
} g_led = {ESP_OK, false, 0};

esp_err_t config_repository_load_led_brightness(uint8_t *out, bool *found)
{
    *found = g_led.found;
    *out = g_led.value;
    return g_led.ret;
}

esp_err_t config_repository_save_led_brightness(uint8_t value)
{
    if (g_led.ret == ESP_OK) {
        g_led.found = true;
        g_led.value = value;
    }
    return g_led.ret;
}

static struct {
    esp_err_t ret;
    bool found;
    gateway_mqtt_settings_t value;
} g_mqtt = {ESP_OK, false, {0}};

esp_err_t config_repository_load_mqtt_settings(gateway_mqtt_settings_t *out, bool *found)
{
    *found = g_mqtt.found;
    *out = g_mqtt.value;
    return g_mqtt.ret;
}

esp_err_t config_repository_save_mqtt_settings(const gateway_mqtt_settings_t *settings)
{
    if (g_mqtt.ret == ESP_OK) {
        g_mqtt.found = true;
        g_mqtt.value = *settings;
    }
    return g_mqtt.ret;
}

esp_err_t config_repository_clear_mqtt_settings(void)
{
    return ESP_OK;
}

esp_err_t device_repository_clear(void)
{
    return g_stub.clear_devices_ret;
}

esp_err_t storage_partitions_init_nvs(void)
{
    return ESP_OK;
}

esp_err_t storage_partitions_erase_zigbee_storage(void)
{
    return g_stub.erase_zb_storage_ret;
}

esp_err_t storage_partitions_erase_zigbee_factory(void)
{
    return g_stub.erase_zb_fct_ret;
}

static void test_validate_wifi_credentials_rules(void)
{
    assert(config_service_validate_wifi_credentials(NULL, "12345678") == GATEWAY_STATUS_INVALID_ARG);
    assert(config_service_validate_wifi_credentials("ssid", NULL) == GATEWAY_STATUS_INVALID_ARG);
    assert(config_service_validate_wifi_credentials("", "12345678") == GATEWAY_STATUS_INVALID_ARG);
    assert(config_service_validate_wifi_credentials("ssid", "1234567") == GATEWAY_STATUS_INVALID_ARG);
    assert(config_service_validate_wifi_credentials("ssid", "12345678") == GATEWAY_STATUS_OK);
}

static void test_wifi_credentials_of_maximum_length(void)
{
    static const char ssid[] = "12345678901234567890123456789012";
    static const char key[] = "0123456789abcdefABCDEF00000000000123456789abcdefABCDEF0000000000";
    static const char text[] = "0123456789abcdefABCDEF00000000000123456789abcdefABCDEF000000000z";
    assert(strlen(ssid) == GATEWAY_WIFI_SSID_MAX_LEN && strlen(key) == GATEWAY_WIFI_PASSWORD_MAX_LEN);

    assert(config_service_validate_wifi_credentials(ssid, key) == GATEWAY_STATUS_OK);
    assert(config_service_validate_wifi_credentials(ssid, text) == GATEWAY_STATUS_INVALID_ARG);
    assert(config_service_validate_wifi_credentials(ssid, text + 1) == GATEWAY_STATUS_OK);

    uint8_t ssid_field[GATEWAY_WIFI_SSID_MAX_LEN];
    uint8_t password_field[GATEWAY_WIFI_PASSWORD_MAX_LEN];
    wifi_credential_to_field(ssid_field, sizeof(ssid_field), ssid);
    wifi_credential_to_field(password_field, sizeof(password_field), key);
    assert(memcmp(ssid_field, ssid, sizeof(ssid_field)) == 0);
    assert(memcmp(password_field, key, sizeof(password_field)) == 0);

    wifi_credential_to_field(ssid_field, sizeof(ssid_field), "Home");
    assert(memcmp(ssid_field, "Home\0\0", 6) == 0 && ssid_field[sizeof(ssid_field) - 1] == 0);
}

static void test_save_wifi_credentials_delegates_only_when_valid(void)
{
    reset_stub();
    assert(config_service_save_wifi_credentials("HomeWiFi", "goodpass") == GATEWAY_STATUS_OK);
    assert(g_stub.save_calls == 1);
    assert(strcmp(g_stub.saved_ssid, "HomeWiFi") == 0);
    assert(strcmp(g_stub.saved_password, "goodpass") == 0);

    reset_stub();
    assert(config_service_save_wifi_credentials("HomeWiFi", "short") == GATEWAY_STATUS_INVALID_ARG);
    assert(g_stub.save_calls == 0);
}

static void test_load_wifi_credentials_sanitizes_invalid_storage_data(void)
{
    reset_stub();
    g_stub.load_found = true;
    strncpy(g_stub.load_ssid, "MySSID", sizeof(g_stub.load_ssid) - 1);
    strncpy(g_stub.load_password, "1234", sizeof(g_stub.load_password) - 1);

    char ssid[33];
    char password[65];
    bool loaded = true;
    assert(config_service_load_wifi_credentials(ssid, sizeof(ssid), password, sizeof(password), &loaded) == GATEWAY_STATUS_OK);
    assert(loaded == false);
    assert(ssid[0] == '\0');
    assert(password[0] == '\0');
}

static void test_load_wifi_credentials_passthrough_and_args(void)
{
    reset_stub();
    char ssid[33];
    char password[65];
    bool loaded = false;

    assert(config_service_load_wifi_credentials(NULL, sizeof(ssid), password, sizeof(password), &loaded) ==
           GATEWAY_STATUS_INVALID_ARG);

    g_stub.load_ret = ESP_FAIL;
    assert(config_service_load_wifi_credentials(ssid, sizeof(ssid), password, sizeof(password), &loaded) ==
           GATEWAY_STATUS_FAIL);

    reset_stub();
    g_stub.load_found = true;
    strncpy(g_stub.load_ssid, "Office", sizeof(g_stub.load_ssid) - 1);
    strncpy(g_stub.load_password, "supersecret", sizeof(g_stub.load_password) - 1);
    assert(config_service_load_wifi_credentials(ssid, sizeof(ssid), password, sizeof(password), &loaded) ==
           GATEWAY_STATUS_OK);
    assert(loaded == true);
    assert(strcmp(ssid, "Office") == 0);
    assert(strcmp(password, "supersecret") == 0);
}

static void test_schema_and_factory_report(void)
{
    reset_stub();
    g_stub.schema_found = false;
    g_stub.schema_version = 0;
    assert(config_service_init_or_migrate() == GATEWAY_STATUS_OK);
    assert(g_stub.schema_set_calls == 1);

    int32_t version = 0;
    assert(config_service_get_schema_version(&version) == GATEWAY_STATUS_OK);
    assert(version == CONFIG_SERVICE_SCHEMA_VERSION_CURRENT);
    assert(config_service_get_last_factory_reset_report(NULL) == GATEWAY_STATUS_INVALID_ARG);

    g_stub.clear_wifi_ret = ESP_OK;
    g_stub.clear_devices_ret = ESP_FAIL;
    g_stub.erase_zb_storage_ret = ESP_ERR_NOT_FOUND;
    g_stub.erase_zb_fct_ret = ESP_ERR_INVALID_SIZE;
    assert(config_service_factory_reset() == GATEWAY_STATUS_FAIL);

    config_service_factory_reset_report_t out = {0};
    assert(config_service_get_last_factory_reset_report(&out) == GATEWAY_STATUS_OK);
    assert(out.devices_err == GATEWAY_STATUS_FAIL);
    assert(out.zigbee_storage_err == GATEWAY_STATUS_NOT_FOUND);
}

static void test_led_brightness(void)
{
    assert(config_service_get_led_brightness() == GATEWAY_LED_BRIGHTNESS_DIM);
    assert(config_service_set_led_brightness(GATEWAY_LED_BRIGHTNESS_BRIGHT) == GATEWAY_STATUS_OK);
    assert(g_led.value == 2 && config_service_get_led_brightness() == GATEWAY_LED_BRIGHTNESS_BRIGHT);
    assert(config_service_set_led_brightness((gateway_led_brightness_t)3) == GATEWAY_STATUS_INVALID_ARG);

    g_led.ret = ESP_FAIL;
    assert(config_service_set_led_brightness(GATEWAY_LED_BRIGHTNESS_OFF) != GATEWAY_STATUS_OK);
    assert(config_service_get_led_brightness() == GATEWAY_LED_BRIGHTNESS_BRIGHT);
    /* An unreadable or unknown record does not stop the start. */
    assert(config_service_init_or_migrate() == GATEWAY_STATUS_OK);
    g_led.ret = ESP_OK;
    g_led.value = 77;
    assert(config_service_init_or_migrate() == GATEWAY_STATUS_OK);
    assert(config_service_get_led_brightness() == GATEWAY_LED_BRIGHTNESS_BRIGHT);

    g_led.value = 0;
    assert(config_service_init_or_migrate() == GATEWAY_STATUS_OK);
    assert(config_service_get_led_brightness() == GATEWAY_LED_BRIGHTNESS_OFF);
}

static void test_mqtt_settings(void)
{
    gateway_mqtt_settings_t out;
    /* A record that does not make sense is the same as none. */
    memset(&g_mqtt.value, 'x', sizeof(g_mqtt.value));
    g_mqtt.value.enabled = true;
    g_mqtt.found = true;
    assert(config_service_get_mqtt_settings(&out) == GATEWAY_STATUS_OK);
    assert(!out.enabled && out.port == GATEWAY_MQTT_DEFAULT_PORT && out.host[0] == '\0' && out.password[0] == '\0');
    g_mqtt.found = false;

    gateway_mqtt_settings_t in = {.enabled = true, .port = 1883, .host = "192.168.1.10", .username = "gw", .password = "one"};
    assert(config_service_set_mqtt_settings(&in, false) == GATEWAY_STATUS_OK);
    assert(config_service_get_mqtt_settings(&out) == GATEWAY_STATUS_OK);
    assert(out.enabled && out.port == 1883 && strcmp(out.host, "192.168.1.10") == 0 && strcmp(out.password, "one") == 0);

    /* Turning it off without the password keeps the password. */
    in.enabled = false;
    strcpy(in.password, "ignored");
    assert(config_service_set_mqtt_settings(&in, true) == GATEWAY_STATUS_OK);
    assert(!g_mqtt.value.enabled && strcmp(g_mqtt.value.password, "one") == 0);

    /* The saved password does not go to another server or user. */
    gateway_mqtt_settings_t other = in;
    strcpy(other.host, "192.168.1.11");
    assert(config_service_set_mqtt_settings(&other, true) == GATEWAY_STATUS_INVALID_STATE);
    other = in;
    other.port = 1884;
    assert(config_service_set_mqtt_settings(&other, true) == GATEWAY_STATUS_INVALID_STATE);
    other = in;
    strcpy(other.username, "someone");
    assert(config_service_set_mqtt_settings(&other, true) == GATEWAY_STATUS_INVALID_STATE);
    assert(strcmp(g_mqtt.value.host, "192.168.1.10") == 0 && strcmp(g_mqtt.value.username, "gw") == 0);
    strcpy(other.password, "two");
    assert(config_service_set_mqtt_settings(&other, false) == GATEWAY_STATUS_OK);
    assert(strcmp(g_mqtt.value.password, "two") == 0);

    /* Without a user name there is no password either. */
    other.username[0] = '\0';
    strcpy(other.host, "broker.lan");
    assert(config_service_set_mqtt_settings(&other, true) == GATEWAY_STATUS_OK);
    assert(g_mqtt.value.password[0] == '\0');

    other = in;
    other.enabled = true;
    other.host[0] = '\0';
    assert(config_service_set_mqtt_settings(&other, false) == GATEWAY_STATUS_INVALID_ARG);
    other.enabled = false;
    assert(config_service_set_mqtt_settings(&other, false) == GATEWAY_STATUS_OK);
    assert(g_mqtt.value.username[0] == '\0' && g_mqtt.value.password[0] == '\0');
    other = in;
    other.port = 0;
    assert(config_service_set_mqtt_settings(&other, false) == GATEWAY_STATUS_INVALID_ARG);
    other = in;
    strcpy(other.host, "mqtt://host");
    assert(config_service_set_mqtt_settings(&other, false) == GATEWAY_STATUS_INVALID_ARG);

    g_mqtt.ret = ESP_FAIL;
    assert(config_service_get_mqtt_settings(&out) != GATEWAY_STATUS_OK && !out.enabled);
    assert(config_service_set_mqtt_settings(&in, true) != GATEWAY_STATUS_OK);
    g_mqtt.ret = ESP_OK;
}

static void test_active_ap_password(void)
{
    char out[64];
    assert(config_service_get_active_ap_password(out, sizeof(out)) == GATEWAY_STATUS_NOT_FOUND);
    config_service_set_active_ap_password("abcd-efgh-6789");
    assert(config_service_get_active_ap_password(out, 14) == GATEWAY_STATUS_INVALID_ARG);
    assert(config_service_get_active_ap_password(out, 15) == GATEWAY_STATUS_OK);
    assert(strcmp(out, "abcd-efgh-6789") == 0);
}

int main(void)
{
    test_active_ap_password();
    test_led_brightness();
    test_mqtt_settings();
    printf("Running host tests: core_config_service_host_test\n");
    test_validate_wifi_credentials_rules();
    test_wifi_credentials_of_maximum_length();
    test_save_wifi_credentials_delegates_only_when_valid();
    test_load_wifi_credentials_sanitizes_invalid_storage_data();
    test_load_wifi_credentials_passthrough_and_args();
    test_schema_and_factory_report();
    printf("Host tests passed: core_config_service_host_test\n");
    return 0;
}
