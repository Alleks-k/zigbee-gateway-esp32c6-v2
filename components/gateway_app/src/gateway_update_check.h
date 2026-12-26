#pragma once

#include "esp_err.h"
#include "state_store.h"

/*
 * On the first start after an update, watches whether the new firmware works and then keeps it or returns to the
 * previous one. Any reset before that also returns to the previous one: the bootloader does it. Does nothing on other
 * starts. Call before anything that could hang.
 */
esp_err_t gateway_update_check_start(void);

/* Until this is called the firmware counts as not working. */
void gateway_update_check_set_state(gateway_state_handle_t gateway_state);
