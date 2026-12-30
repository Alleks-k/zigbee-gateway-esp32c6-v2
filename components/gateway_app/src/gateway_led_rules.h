#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gateway_config_types.h"

/* Without a working Zigbee network this long after its start, the gateway shows a failure. */
#define GATEWAY_LED_ZIGBEE_FAILED_MS 30000
/* How long a joined device is shown: three flashes. */
#define GATEWAY_LED_JOINED_MS 1200

/* The most important first: when several apply, the first one is shown. */
typedef enum {
    GATEWAY_LED_CLEAR_PASSWORD = 0, /* BOOT is held long enough to clear the web password */
    GATEWAY_LED_OPEN_SETUP,         /* BOOT is held long enough to open setup mode */
    GATEWAY_LED_UPDATING,
    GATEWAY_LED_ZIGBEE_FAILED,
    GATEWAY_LED_SETUP_MODE,
    GATEWAY_LED_DEVICE_JOINED,
    GATEWAY_LED_ON_TRIAL, /* above the open network: it is open after every start, and power must stay on */
    GATEWAY_LED_NETWORK_OPEN,
    GATEWAY_LED_STARTING,
    GATEWAY_LED_OFFLINE,
    GATEWAY_LED_MQTT_FAILED,
    GATEWAY_LED_WORKING,
} gateway_led_signal_t;

typedef struct {
    uint32_t button_held_ms;
    bool updating;
    bool access_point;
    bool on_trial; /* new firmware is still being checked */
    bool network_open;
    bool zigbee_up;
    int64_t zigbee_waited_ms; /* since Zigbee was started; 0 if it was not */
    int64_t joined_ago_ms;    /* since a device joined; negative if none has */
    bool wifi_connected;
    bool mqtt_failed; /* turned on, but there is no connection to the broker */
} gateway_led_inputs_t;

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} gateway_led_color_t;

gateway_led_signal_t gateway_led_pick(const gateway_led_inputs_t *in);

/* shown_ms: how long this signal has been shown. Signals that need attention stay visible with the LED turned off. */
gateway_led_color_t gateway_led_color(gateway_led_signal_t signal, int64_t shown_ms, gateway_led_brightness_t brightness);
