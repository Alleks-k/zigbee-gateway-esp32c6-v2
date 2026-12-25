#pragma once

#include "esp_err.h"

/* Holding BOOT for 10 seconds clears the web password and restarts. Wi-Fi and devices are kept. */
esp_err_t gateway_recovery_button_start(void);
