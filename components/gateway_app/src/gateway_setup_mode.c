#include "gateway_setup_mode.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "gateway_setup_rules.h"
#include "wifi_init.h"

#include <stdint.h>

/* Arbitrary values: after a power cut this memory holds noise, which must read as NORMAL. */
#define NEXT_NORMAL 0U
#define NEXT_SETUP 0x5a6d17c3U
/* Normal start; setup mode has been open since the router was last connected. */
#define NEXT_NORMAL_AFTER_SETUP 0x3c91e24bU

static const char *TAG = "SETUP_MODE";
static RTC_NOINIT_ATTR uint32_t s_next_start;
static int64_t s_last_seen_ms;

bool gateway_setup_mode_take_request(void)
{
    if (s_next_start != NEXT_SETUP) {
        return false;
    }
    s_next_start = NEXT_NORMAL;
    return true;
}

void gateway_setup_mode_open(void)
{
    ESP_LOGW(TAG, "Restarting in setup mode");
    s_next_start = NEXT_SETUP;
    esp_restart();
}

void gateway_setup_mode_poll(gateway_state_handle_t gateway_state, const wifi_runtime_ctx_t *wifi)
{
    if (!wifi->has_credentials) {
        /* Nothing to return to: the access point stays until a network is saved. */
        return;
    }

    int64_t now_ms = esp_timer_get_time() / 1000;
    if (wifi->setup_mode) {
        if (wifi_ap_has_clients(wifi)) {
            s_last_seen_ms = now_ms;
        }
        if (gateway_setup_is_over(now_ms, s_last_seen_ms)) {
            ESP_LOGW(TAG, "Setup mode is over, restarting");
            s_next_start = NEXT_NORMAL_AFTER_SETUP;
            esp_restart();
        }
        return;
    }

    gateway_wifi_state_t state = {0};
    if (gateway_state_get_wifi(gateway_state, &state) != GATEWAY_STATUS_OK) {
        return;
    }
    if (state.sta_connected) {
        s_last_seen_ms = now_ms;
        s_next_start = NEXT_NORMAL;
    } else if (gateway_setup_is_due(s_next_start == NEXT_NORMAL_AFTER_SETUP, now_ms, s_last_seen_ms)) {
        ESP_LOGW(TAG, "No connection to the router for a long time");
        gateway_setup_mode_open();
    }
}
