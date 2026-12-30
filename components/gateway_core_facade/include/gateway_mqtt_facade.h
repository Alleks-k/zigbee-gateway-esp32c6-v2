#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "gateway_config_types.h"

/* The password is included: never send it out. */
esp_err_t gateway_mqtt_facade_get_settings(gateway_mqtt_settings_t *out);
/* See config_service_set_mqtt_settings(). New settings are applied without a restart. */
esp_err_t gateway_mqtt_facade_set_settings(const gateway_mqtt_settings_t *settings, bool keep_password);
gateway_mqtt_state_t gateway_mqtt_facade_get_state(void);
