#pragma once

#include "esp_err.h"
#include "gateway_config_types.h"

/* Connects with the saved settings and keeps the connection. Call once, when the network stack is up. */
esp_err_t gateway_mqtt_start(void);
/* Applies the saved settings in the background. Does nothing before gateway_mqtt_start(). From any task. */
void gateway_mqtt_settings_changed(void);
/* From any task. After a change: connecting until the new settings are in use, even if they turn MQTT off. */
gateway_mqtt_state_t gateway_mqtt_get_state(void);
