#pragma once

#include <stdbool.h>
#include <stdint.h>

/* BOOT button: released after this long, it asks for setup mode. */
#define GATEWAY_BUTTON_SETUP_MS 3000
/* Held this long, it clears the web password. */
#define GATEWAY_BUTTON_CLEAR_PASSWORD_MS 10000

/* Without the router this long, the gateway opens setup mode itself. */
#define GATEWAY_SETUP_AFTER_OFFLINE_MS (60LL * 60 * 1000)
/* The next times are rarer: Zigbee does not work in setup mode. */
#define GATEWAY_SETUP_AGAIN_AFTER_OFFLINE_MS (6LL * 60 * 60 * 1000)
/* Setup mode ends after this long without anyone on the access point. */
#define GATEWAY_SETUP_IDLE_MS (10LL * 60 * 1000)
/* A phone that joins the access point by itself must not keep Zigbee off for good. */
#define GATEWAY_SETUP_MAX_MS (30LL * 60 * 1000)

typedef enum {
    GATEWAY_BUTTON_NONE = 0,
    GATEWAY_BUTTON_SETUP,
    GATEWAY_BUTTON_CLEAR_PASSWORD,
} gateway_button_action_t;

/* Call every step_ms. Zero-initialize *held_ms before the first call. */
gateway_button_action_t gateway_button_step(uint32_t *held_ms, bool pressed, uint32_t step_ms);

/* now_ms counts from start; online_ms is when the router was last connected, 0 if it has not been. */
bool gateway_setup_is_due(bool opened_before, int64_t now_ms, int64_t online_ms);

/* now_ms counts from start; client_ms is when someone was last on the access point, 0 if nobody has been. */
bool gateway_setup_is_over(int64_t now_ms, int64_t client_ms);
