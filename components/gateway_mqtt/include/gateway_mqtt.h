#pragma once

#include "device_service.h"
#include "esp_err.h"
#include "gateway_config_types.h"
#include "zigbee_service.h"

/*
 * Connects with the saved settings, keeps the connection and shows the lamps in Home Assistant. Call once, when the
 * network stack is up. The handles must stay valid.
 */
esp_err_t gateway_mqtt_start(device_service_handle_t device_service, zigbee_service_handle_t zigbee_service);
/* Applies the saved settings in the background. Does nothing before gateway_mqtt_start(). From any task. */
void gateway_mqtt_settings_changed(void);
/* From any task. After a change: connecting until the new settings are in use, even if they turn MQTT off. */
gateway_mqtt_state_t gateway_mqtt_get_state(void);
