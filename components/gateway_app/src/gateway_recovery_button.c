#include "gateway_recovery_button.h"

#include "config_service.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdbool.h>

#define BOOT_BUTTON_GPIO GPIO_NUM_9
#define POLL_MS 100
#define HOLD_MS 10000

static const char *TAG = "RECOVERY_BUTTON";

static bool button_pressed(void)
{
    return gpio_get_level(BOOT_BUTTON_GPIO) == 0;
}

static void recovery_button_task(void *arg)
{
    (void)arg;
    uint32_t held_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        held_ms = button_pressed() ? held_ms + POLL_MS : 0;
        if (held_ms < HOLD_MS) {
            continue;
        }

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
        held_ms = 0;
    }
}

esp_err_t gateway_recovery_button_start(void)
{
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
