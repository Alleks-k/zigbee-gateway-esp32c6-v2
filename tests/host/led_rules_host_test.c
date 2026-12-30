#include "gateway_led_rules.h"

#include <assert.h>
#include <stdio.h>

static bool same(gateway_led_color_t a, gateway_led_color_t b)
{
    return a.red == b.red && a.green == b.green && a.blue == b.blue;
}

static bool is_dark(gateway_led_color_t color)
{
    return same(color, (gateway_led_color_t){0});
}

/* Everything applies at once; taking the causes away one by one must reveal the next signal. */
static void test_order(void)
{
    gateway_led_inputs_t in = {
        .button_held_ms = 10000,
        .updating = true,
        .access_point = true,
        .network_open = true,
        .zigbee_waited_ms = 30000,
        .joined_ago_ms = 0,
    };
    assert(gateway_led_pick(&in) == GATEWAY_LED_CLEAR_PASSWORD);
    in.button_held_ms = 9900;
    assert(gateway_led_pick(&in) == GATEWAY_LED_OPEN_SETUP);
    in.button_held_ms = 3000;
    assert(gateway_led_pick(&in) == GATEWAY_LED_OPEN_SETUP);
    in.on_trial = true;
    assert(gateway_led_pick(&in) == GATEWAY_LED_UPDATING);
    in.on_trial = false;
    in.button_held_ms = 2900;
    assert(gateway_led_pick(&in) == GATEWAY_LED_UPDATING);
    in.updating = false;
    assert(gateway_led_pick(&in) == GATEWAY_LED_ZIGBEE_FAILED);
    in.zigbee_waited_ms = 29900;
    assert(gateway_led_pick(&in) == GATEWAY_LED_SETUP_MODE);
    in.access_point = false;
    in.on_trial = true;
    assert(gateway_led_pick(&in) == GATEWAY_LED_DEVICE_JOINED);
    in.joined_ago_ms = GATEWAY_LED_JOINED_MS;
    assert(gateway_led_pick(&in) == GATEWAY_LED_ON_TRIAL);
    in.on_trial = false;
    assert(gateway_led_pick(&in) == GATEWAY_LED_NETWORK_OPEN);
    in.network_open = false;
    assert(gateway_led_pick(&in) == GATEWAY_LED_STARTING);
    in.zigbee_up = true;
    in.zigbee_waited_ms = 1000000;
    in.joined_ago_ms = -1;
    assert(gateway_led_pick(&in) == GATEWAY_LED_OFFLINE);
    in.mqtt_failed = true;
    assert(gateway_led_pick(&in) == GATEWAY_LED_OFFLINE);
    in.wifi_connected = true;
    assert(gateway_led_pick(&in) == GATEWAY_LED_MQTT_FAILED);
    in.mqtt_failed = false;
    assert(gateway_led_pick(&in) == GATEWAY_LED_WORKING);
}

static void test_start(void)
{
    gateway_led_inputs_t in = {.joined_ago_ms = -1, .wifi_connected = true};
    assert(gateway_led_pick(&in) == GATEWAY_LED_STARTING);
}

static void test_blinking(void)
{
    const gateway_led_brightness_t dim = GATEWAY_LED_BRIGHTNESS_DIM;
    int flashes = 0;
    bool was_dark = true;
    for (int64_t ms = 0; ms < GATEWAY_LED_JOINED_MS; ms += 100) {
        bool dark = is_dark(gateway_led_color(GATEWAY_LED_DEVICE_JOINED, ms, dim));
        flashes += was_dark && !dark;
        was_dark = dark;
    }
    assert(flashes == 3);
    assert(!is_dark(gateway_led_color(GATEWAY_LED_SETUP_MODE, 900, dim)));
    assert(is_dark(gateway_led_color(GATEWAY_LED_SETUP_MODE, 1000, dim)));
    assert(is_dark(gateway_led_color(GATEWAY_LED_OPEN_SETUP, 200, dim)));
    for (int64_t ms = 0; ms < 5000; ms += 100) {
        assert(!is_dark(gateway_led_color(GATEWAY_LED_WORKING, ms, dim)));
        assert(!is_dark(gateway_led_color(GATEWAY_LED_OFFLINE, ms, dim)));
        assert(!is_dark(gateway_led_color(GATEWAY_LED_ZIGBEE_FAILED, ms, dim)));
    }
}

static void test_brightness(void)
{
    for (int s = GATEWAY_LED_CLEAR_PASSWORD; s <= GATEWAY_LED_WORKING; s++) {
        gateway_led_signal_t signal = (gateway_led_signal_t)s;
        gateway_led_color_t off = gateway_led_color(signal, 0, GATEWAY_LED_BRIGHTNESS_OFF);
        gateway_led_color_t dim = gateway_led_color(signal, 0, GATEWAY_LED_BRIGHTNESS_DIM);
        gateway_led_color_t bright = gateway_led_color(signal, 0, GATEWAY_LED_BRIGHTNESS_BRIGHT);
        assert(!is_dark(dim));
        assert(bright.red + bright.green + bright.blue > 4 * (dim.red + dim.green + dim.blue));
        if (signal <= GATEWAY_LED_ZIGBEE_FAILED) {
            assert(same(off, dim));
        } else {
            assert(is_dark(off));
        }
    }
    gateway_led_color_t orange = gateway_led_color(GATEWAY_LED_OFFLINE, 0, GATEWAY_LED_BRIGHTNESS_DIM);
    assert(orange.red > orange.green && orange.green > 0 && orange.blue == 0);
}

int main(void)
{
    test_order();
    test_start();
    test_blinking();
    test_brightness();
    printf("Host tests passed: led_rules_host_test\n");
    return 0;
}
