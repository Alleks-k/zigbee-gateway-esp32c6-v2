#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "gateway_app_runtime.h"

/* Shows the state of the gateway with the colour LED of the board. The handles must outlive the program. */
esp_err_t gateway_status_led_start(const gateway_app_runtime_handles_t *handles);

/* From now on Zigbee is expected to work; if it does not, the LED shows a failure. */
void gateway_status_led_expect_zigbee(void);

/* How long the BOOT button has been held, 0 when released. */
void gateway_status_led_set_button(uint32_t held_ms);
