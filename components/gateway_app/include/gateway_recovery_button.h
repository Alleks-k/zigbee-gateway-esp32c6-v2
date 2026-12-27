#pragma once

#include "esp_err.h"
#include "state_store.h"
#include "wifi_context.h"

/*
 * BOOT button: 3 seconds restarts in setup mode, 10 seconds clears the web password and restarts. Wi-Fi and devices
 * are kept. The same task opens setup mode after a long time without the router. Both handles must stay valid.
 */
esp_err_t gateway_recovery_button_start(gateway_state_handle_t gateway_state, const wifi_runtime_ctx_t *wifi);
