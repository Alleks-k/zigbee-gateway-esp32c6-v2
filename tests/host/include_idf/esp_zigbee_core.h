#pragma once

/* The part of the Zigbee SDK used by zigbee_service.c, for host tests. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

bool esp_zb_lock_acquire(uint32_t ticks);
void esp_zb_lock_release(void);
esp_err_t esp_zb_bdb_open_network(uint8_t seconds);
