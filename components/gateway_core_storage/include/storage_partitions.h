#pragma once

#include "esp_err.h"

/* Initializes NVS, or erases it first if it cannot be used as it is. */
esp_err_t storage_partitions_init_nvs(void);
esp_err_t storage_partitions_erase_zigbee_storage(void);
esp_err_t storage_partitions_erase_zigbee_factory(void);
