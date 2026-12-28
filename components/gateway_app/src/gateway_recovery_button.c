#include "gateway_recovery_button.h"

#include "config_service.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_setup_mode.h"
#include "gateway_setup_rules.h"
#include "gateway_status_led.h"
#include "gateway_update_check.h"

#include <stdbool.h>

#define BOOT_BUTTON_GPIO GPIO_NUM_9
#define POLL_MS 100

static const char *TAG = "RECOVERY_BUTTON";
static gateway_state_handle_t s_gateway_state;
static const wifi_runtime_ctx_t *s_wifi;

static bool button_pressed(void)
{
    return gpio_get_level(BOOT_BUTTON_GPIO) == 0;
}

static void clear_password(void)
{
    gateway_status_t status = config_service_clear_web_auth();
    if (status == GATEWAY_STATUS_OK) {
        ESP_LOGW(TAG, "Web password cleared, release the button to restart");
    } else {
        ESP_LOGE(TAG, "Failed to clear the web password (%d)", (int)status);
    }
    /* BOOT held during a reset would select download mode. */
    while (button_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
    if (status == GATEWAY_STATUS_OK) {
        esp_restart();
    }
}

static void recovery_button_task(void *arg)
{
    (void)arg;
    uint32_t held_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        gateway_button_action_t action = gateway_button_step(&held_ms, button_pressed(), POLL_MS);
        gateway_status_led_set_button(held_ms);
        switch (action) {
        case GATEWAY_BUTTON_SETUP:
            /* A restart would discard a new firmware that is still being checked. */
            if (gateway_update_check_on_trial()) {
                ESP_LOGW(TAG, "Setup mode is not available while a new firmware is being checked");
            } else {
                gateway_setup_mode_open();
            }
            break;
        case GATEWAY_BUTTON_CLEAR_PASSWORD:
            clear_password();
            break;
        case GATEWAY_BUTTON_NONE:
        default:
            break;
        }
        if (held_ms == 0) {
            gateway_setup_mode_poll(s_gateway_state, s_wifi);
        }
    }
}

esp_err_t gateway_recovery_button_start(gateway_state_handle_t gateway_state, const wifi_runtime_ctx_t *wifi)
{
    s_gateway_state = gateway_state;
    s_wifi = wifi;
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << BOOT_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&config);
    if (ret != ESP_OK) {
        return ret;
    }
    return xTaskCreate(recovery_button_task, "recovery_btn", 3072, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
