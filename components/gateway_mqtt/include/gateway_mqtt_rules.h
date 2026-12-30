#pragma once

#include <stdbool.h>

#include "gateway_config_types.h"

typedef enum {
    GATEWAY_MQTT_EVENT_CONNECTED = 0,
    GATEWAY_MQTT_EVENT_BAD_LOGIN,
    GATEWAY_MQTT_EVENT_REFUSED,
    GATEWAY_MQTT_EVENT_NETWORK_ERROR,
    GATEWAY_MQTT_EVENT_DISCONNECTED, /* also follows each of the errors above */
} gateway_mqtt_event_t;

/* The reason of a failure stays visible between the attempts to connect. */
gateway_mqtt_state_t gateway_mqtt_next_state(gateway_mqtt_state_t state, gateway_mqtt_event_t event);
/* MQTT is turned on, but the last attempt or connection failed. */
bool gateway_mqtt_failed(gateway_mqtt_state_t state);
