#include "gateway_led_rules.h"

#include "gateway_setup_rules.h"

#define LEVEL_DIM 12
#define LEVEL_BRIGHT 96

#define BLINK_FAST_MS 200
#define BLINK_MS 500
#define BLINK_SLOW_MS 1000

typedef struct {
    gateway_led_color_t color;
    uint16_t half_period_ms; /* 0: steady */
} led_look_t;

static const led_look_t s_looks[] = {
    [GATEWAY_LED_CLEAR_PASSWORD] = {{255, 0, 0}, BLINK_FAST_MS},
    [GATEWAY_LED_OPEN_SETUP] = {{160, 0, 255}, BLINK_FAST_MS},
    [GATEWAY_LED_UPDATING] = {{0, 200, 255}, BLINK_FAST_MS},
    [GATEWAY_LED_ZIGBEE_FAILED] = {{255, 0, 0}, 0},
    [GATEWAY_LED_SETUP_MODE] = {{160, 0, 255}, BLINK_SLOW_MS},
    [GATEWAY_LED_DEVICE_JOINED] = {{0, 255, 0}, BLINK_FAST_MS},
    [GATEWAY_LED_ON_TRIAL] = {{0, 200, 255}, BLINK_SLOW_MS},
    [GATEWAY_LED_NETWORK_OPEN] = {{0, 0, 255}, BLINK_MS},
    [GATEWAY_LED_STARTING] = {{130, 130, 130}, BLINK_MS},
    [GATEWAY_LED_OFFLINE] = {{255, 80, 0}, 0},
    [GATEWAY_LED_MQTT_FAILED] = {{255, 80, 0}, BLINK_MS},
    /* Shown day and night, so weaker than the rest. */
    [GATEWAY_LED_WORKING] = {{0, 130, 0}, 0},
};

gateway_led_signal_t gateway_led_pick(const gateway_led_inputs_t *in)
{
    if (in->button_held_ms >= GATEWAY_BUTTON_CLEAR_PASSWORD_MS) {
        return GATEWAY_LED_CLEAR_PASSWORD;
    }
    /* The button does not open setup mode while a new firmware is being checked. */
    if (in->button_held_ms >= GATEWAY_BUTTON_SETUP_MS && !in->on_trial) {
        return GATEWAY_LED_OPEN_SETUP;
    }
    if (in->updating) {
        return GATEWAY_LED_UPDATING;
    }
    if (!in->zigbee_up && in->zigbee_waited_ms >= GATEWAY_LED_ZIGBEE_FAILED_MS) {
        return GATEWAY_LED_ZIGBEE_FAILED;
    }
    if (in->access_point) {
        return GATEWAY_LED_SETUP_MODE;
    }
    if (in->joined_ago_ms >= 0 && in->joined_ago_ms < GATEWAY_LED_JOINED_MS) {
        return GATEWAY_LED_DEVICE_JOINED;
    }
    if (in->on_trial) {
        return GATEWAY_LED_ON_TRIAL;
    }
    if (in->network_open) {
        return GATEWAY_LED_NETWORK_OPEN;
    }
    if (!in->zigbee_up) {
        return GATEWAY_LED_STARTING;
    }
    if (!in->wifi_connected) {
        return GATEWAY_LED_OFFLINE;
    }
    return in->mqtt_failed ? GATEWAY_LED_MQTT_FAILED : GATEWAY_LED_WORKING;
}

static uint8_t scale(uint8_t value, uint32_t level)
{
    return (uint8_t)((value * level + 127) / 255);
}

gateway_led_color_t gateway_led_color(gateway_led_signal_t signal, int64_t shown_ms, gateway_led_brightness_t brightness)
{
    const led_look_t *look = &s_looks[signal];
    const gateway_led_color_t dark = {0};
    if (look->half_period_ms != 0 && (shown_ms / look->half_period_ms) % 2 != 0) {
        return dark;
    }
    if (brightness == GATEWAY_LED_BRIGHTNESS_OFF && signal > GATEWAY_LED_ZIGBEE_FAILED) {
        return dark;
    }
    uint32_t level = brightness == GATEWAY_LED_BRIGHTNESS_BRIGHT ? LEVEL_BRIGHT : LEVEL_DIM;
    return (gateway_led_color_t){
        .red = scale(look->color.red, level),
        .green = scale(look->color.green, level),
        .blue = scale(look->color.blue, level),
    };
}
