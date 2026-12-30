#include "gateway_mqtt_rules.h"

gateway_mqtt_state_t gateway_mqtt_next_state(gateway_mqtt_state_t state, gateway_mqtt_event_t event)
{
    switch (event) {
    case GATEWAY_MQTT_EVENT_CONNECTED:
        return GATEWAY_MQTT_CONNECTED;
    case GATEWAY_MQTT_EVENT_BAD_LOGIN:
        return GATEWAY_MQTT_BAD_LOGIN;
    case GATEWAY_MQTT_EVENT_REFUSED:
        return GATEWAY_MQTT_REFUSED;
    case GATEWAY_MQTT_EVENT_NETWORK_ERROR:
        return GATEWAY_MQTT_UNREACHABLE;
    case GATEWAY_MQTT_EVENT_DISCONNECTED:
        break;
    }
    return state == GATEWAY_MQTT_BAD_LOGIN || state == GATEWAY_MQTT_REFUSED ? state : GATEWAY_MQTT_UNREACHABLE;
}

bool gateway_mqtt_failed(gateway_mqtt_state_t state)
{
    return state == GATEWAY_MQTT_UNREACHABLE || state == GATEWAY_MQTT_BAD_LOGIN || state == GATEWAY_MQTT_REFUSED;
}
