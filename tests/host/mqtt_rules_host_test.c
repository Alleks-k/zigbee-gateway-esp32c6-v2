#include "gateway_mqtt_rules.h"

#include <assert.h>
#include <stdio.h>

static void test_wrong_password_stays_visible(void)
{
    /* The client reports the reason first and the broken connection after it, then tries again. */
    gateway_mqtt_state_t state = gateway_mqtt_next_state(GATEWAY_MQTT_CONNECTING, GATEWAY_MQTT_EVENT_BAD_LOGIN);
    state = gateway_mqtt_next_state(state, GATEWAY_MQTT_EVENT_DISCONNECTED);
    assert(state == GATEWAY_MQTT_BAD_LOGIN);
    assert(gateway_mqtt_next_state(state, GATEWAY_MQTT_EVENT_NETWORK_ERROR) == GATEWAY_MQTT_UNREACHABLE);
    assert(gateway_mqtt_next_state(state, GATEWAY_MQTT_EVENT_CONNECTED) == GATEWAY_MQTT_CONNECTED);
    state = gateway_mqtt_next_state(GATEWAY_MQTT_UNREACHABLE, GATEWAY_MQTT_EVENT_REFUSED);
    assert(gateway_mqtt_next_state(state, GATEWAY_MQTT_EVENT_DISCONNECTED) == GATEWAY_MQTT_REFUSED);
}

static void test_lost_connection(void)
{
    assert(gateway_mqtt_next_state(GATEWAY_MQTT_CONNECTED, GATEWAY_MQTT_EVENT_DISCONNECTED) == GATEWAY_MQTT_UNREACHABLE);
    assert(gateway_mqtt_next_state(GATEWAY_MQTT_CONNECTING, GATEWAY_MQTT_EVENT_DISCONNECTED) == GATEWAY_MQTT_UNREACHABLE);
}

static void test_failed(void)
{
    assert(!gateway_mqtt_failed(GATEWAY_MQTT_OFF));
    assert(!gateway_mqtt_failed(GATEWAY_MQTT_CONNECTING));
    assert(!gateway_mqtt_failed(GATEWAY_MQTT_CONNECTED));
    assert(gateway_mqtt_failed(GATEWAY_MQTT_UNREACHABLE));
    assert(gateway_mqtt_failed(GATEWAY_MQTT_BAD_LOGIN));
    assert(gateway_mqtt_failed(GATEWAY_MQTT_REFUSED));
}

int main(void)
{
    test_wrong_password_stays_visible();
    test_lost_connection();
    test_failed();
    printf("Host tests passed: mqtt_rules_host_test\n");
    return 0;
}
