#pragma once

#include "esp_err.h"
#include "wifi_context.h"

esp_err_t wifi_sta_connect_and_wait(wifi_runtime_ctx_t *ctx);
/* Keep trying in the background after both the station and the fallback AP failed to start. */
void wifi_sta_keep_trying(wifi_runtime_ctx_t *ctx);
