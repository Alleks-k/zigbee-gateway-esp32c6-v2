#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "gateway_zigbee_runtime.h"
#include "state_store.h"

/* The running firmware is not confirmed yet: any reset returns to the previous one. */
bool gateway_update_check_on_trial(void);

/*
 * On the first start after an update, watches whether the new firmware works and then keeps it or returns to the
 * previous one. Any reset before that also returns to the previous one: the bootloader does it. Does nothing on other
 * starts. Call before anything that could hang.
 */
esp_err_t gateway_update_check_start(void);

/* Until this is called the firmware counts as not working. */
void gateway_update_check_set_sources(gateway_state_handle_t gateway_state,
                                      gateway_zigbee_runtime_handle_t zigbee_runtime);
