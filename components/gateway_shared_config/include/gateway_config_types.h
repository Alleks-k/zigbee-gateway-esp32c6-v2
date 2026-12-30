#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "gateway_status.h"

/* Project-wide limits and shared DTOs used across core/web/storage layers. */
#define GATEWAY_WIFI_SSID_MAX_LEN 32
#define GATEWAY_WIFI_PASSWORD_MAX_LEN 64
#define GATEWAY_DEVICE_NAME_MAX_LEN 31

#ifdef CONFIG_GATEWAY_MAX_DEVICES
#define GATEWAY_MAX_DEVICES CONFIG_GATEWAY_MAX_DEVICES
#else
#define GATEWAY_MAX_DEVICES 10
#endif

/* Canonical 64-bit IEEE address type without Zigbee SDK coupling. */
typedef uint8_t gateway_ieee_addr_t[8];

typedef struct {
    char ssid[GATEWAY_WIFI_SSID_MAX_LEN + 1];
    char password[GATEWAY_WIFI_PASSWORD_MAX_LEN + 1];
} gateway_wifi_credentials_t;

/* Brightness of the status LED. Stored, so the values must not change. */
typedef enum {
    GATEWAY_LED_BRIGHTNESS_OFF = 0,
    GATEWAY_LED_BRIGHTNESS_DIM = 1,
    GATEWAY_LED_BRIGHTNESS_BRIGHT = 2,
} gateway_led_brightness_t;

#define GATEWAY_MQTT_HOST_MAX_LEN 63
#define GATEWAY_MQTT_USERNAME_MAX_LEN 64
#define GATEWAY_MQTT_PASSWORD_MAX_LEN 128
#define GATEWAY_MQTT_DEFAULT_PORT 1883

/* Stored as it is, so a change of the layout needs a new storage key. */
typedef struct {
    bool enabled;
    uint16_t port;
    char host[GATEWAY_MQTT_HOST_MAX_LEN + 1];
    char username[GATEWAY_MQTT_USERNAME_MAX_LEN + 1]; /* empty: sign in without a name and password */
    char password[GATEWAY_MQTT_PASSWORD_MAX_LEN + 1];
} gateway_mqtt_settings_t;

typedef enum {
    GATEWAY_MQTT_OFF = 0,
    GATEWAY_MQTT_CONNECTING, /* the first attempt with these settings */
    GATEWAY_MQTT_CONNECTED,
    GATEWAY_MQTT_UNREACHABLE,
    GATEWAY_MQTT_BAD_LOGIN,
    GATEWAY_MQTT_REFUSED,
} gateway_mqtt_state_t;

/* Not a unicast address. Marks a saved device whose address another device has taken; it returns with an announce. */
#define GATEWAY_SHORT_ADDR_NONE 0xFFFF

typedef struct {
    uint16_t short_addr;
    gateway_ieee_addr_t ieee_addr;
    char name[GATEWAY_DEVICE_NAME_MAX_LEN + 1];
} gateway_device_record_t;

typedef struct {
    gateway_status_t wifi_err;
    gateway_status_t devices_err;
    gateway_status_t zigbee_storage_err;
    gateway_status_t zigbee_fct_err;
} gateway_factory_reset_report_t;
