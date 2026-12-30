#include "gateway_status_led.h"

#include "config_service.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_led_rules.h"
#include "gateway_mqtt.h"
#include "gateway_mqtt_rules.h"
#include "gateway_update_check.h"
#include "gateway_zigbee_runtime.h"

#include <stdatomic.h>

/* WS2812 on the ESP32-C6 development boards. */
#define LED_GPIO GPIO_NUM_8
#define LED_RESOLUTION_HZ 10000000 /* 0.1 us */
#define STEP_MS 100
#define TRIAL_CHECK_MS 1000
#define SEND_TIMEOUT_MS 50

static const char *TAG = "STATUS_LED";
static const gateway_app_runtime_handles_t *s_handles;
static rmt_channel_handle_t s_channel;
static rmt_encoder_handle_t s_encoder;
static _Atomic uint32_t s_button_held_ms;
static atomic_bool s_zigbee_expected;

static esp_err_t led_init(void)
{
    const rmt_tx_channel_config_t channel = {
        .gpio_num = LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = LED_RESOLUTION_HZ,
        /* One colour is 24 symbols, so it is sent without refills that a busy processor could delay. */
        .mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL,
        .trans_queue_depth = 1,
    };
    const rmt_bytes_encoder_config_t encoder = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = 1,
    };
    ESP_RETURN_ON_ERROR(rmt_new_tx_channel(&channel, &s_channel), TAG, "channel");
    ESP_RETURN_ON_ERROR(rmt_new_bytes_encoder(&encoder, &s_encoder), TAG, "encoder");
    return rmt_enable(s_channel);
}

static void led_show(gateway_led_color_t color)
{
    const uint8_t bytes[] = {color.green, color.red, color.blue};
    const rmt_transmit_config_t config = {0};
    if (rmt_transmit(s_channel, s_encoder, bytes, sizeof(bytes), &config) == ESP_OK) {
        /* The driver reads the bytes until the end. */
        (void)rmt_tx_wait_all_done(s_channel, SEND_TIMEOUT_MS);
    }
}

static void status_led_task(void *arg)
{
    (void)arg;
    bool on_trial = gateway_update_check_on_trial();
    int64_t trial_checked_ms = 0;
    int64_t zigbee_started_ms = -1;
    int64_t joined_ms = -1;
    uint32_t joined_count = 0;
    int64_t signal_ms = 0;
    gateway_led_signal_t shown = GATEWAY_LED_STARTING;

    for (;; vTaskDelay(pdMS_TO_TICKS(STEP_MS))) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        /* This reads the flash, so not on every step. */
        if (on_trial && now_ms - trial_checked_ms >= TRIAL_CHECK_MS) {
            on_trial = gateway_update_check_on_trial();
            trial_checked_ms = now_ms;
        }
        if (zigbee_started_ms < 0 && atomic_load(&s_zigbee_expected)) {
            zigbee_started_ms = now_ms;
        }
        gateway_zigbee_runtime_view_t zigbee = gateway_zigbee_runtime_get_view(s_handles->zigbee_runtime);
        if (zigbee.joined_count != joined_count) {
            joined_count = zigbee.joined_count;
            joined_ms = now_ms;
        }
        gateway_wifi_state_t wifi = {0};
        (void)gateway_state_get_wifi(s_handles->gateway_state, &wifi);

        const gateway_led_inputs_t inputs = {
            .button_held_ms = atomic_load(&s_button_held_ms),
            .updating = gateway_wifi_system_firmware_in_progress(s_handles->wifi_system),
            .access_point = wifi.fallback_ap_active,
            .on_trial = on_trial,
            .network_open = zigbee.network_open,
            .zigbee_up = zigbee.network_up,
            .zigbee_waited_ms = zigbee_started_ms < 0 ? 0 : now_ms - zigbee_started_ms,
            .joined_ago_ms = joined_ms < 0 ? -1 : now_ms - joined_ms,
            .wifi_connected = wifi.sta_connected,
            .mqtt_failed = gateway_mqtt_failed(gateway_mqtt_get_state()),
        };
        gateway_led_signal_t signal = gateway_led_pick(&inputs);
        if (signal != shown) {
            shown = signal;
            signal_ms = now_ms;
            ESP_LOGI(TAG, "State %d", (int)signal);
        }
        led_show(gateway_led_color(signal, now_ms - signal_ms, config_service_get_led_brightness()));
    }
}

esp_err_t gateway_status_led_start(const gateway_app_runtime_handles_t *handles)
{
    s_handles = handles;
    ESP_RETURN_ON_ERROR(led_init(), TAG, "init");
    return xTaskCreate(status_led_task, "status_led", 3072, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void gateway_status_led_expect_zigbee(void)
{
    atomic_store(&s_zigbee_expected, true);
}

void gateway_status_led_set_button(uint32_t held_ms)
{
    atomic_store(&s_button_held_ms, held_ms);
}
