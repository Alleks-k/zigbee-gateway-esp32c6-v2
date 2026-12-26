#pragma once

/* The part of FreeRTOS used by the host tests. */

#include <stdint.h>

#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) (ms)
