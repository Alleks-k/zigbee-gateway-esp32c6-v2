#pragma once

#include <stdbool.h>

#include "state_store.h"
#include "wifi_context.h"

/*
 * Setup mode: the access point for changing the Wi-Fi network. The radio cannot serve an access point and a Zigbee
 * coordinator together, so the mode is chosen at start and changing it takes a restart.
 */

/* Whether this start is in setup mode. Call once per start: the next one is normal again. */
bool gateway_setup_mode_take_request(void);

/* Restart in setup mode. */
void gateway_setup_mode_open(void);

/* Call regularly: opens setup mode after a long time without the router, and ends it when nobody uses it. */
void gateway_setup_mode_poll(gateway_state_handle_t gateway_state, const wifi_runtime_ctx_t *wifi);
