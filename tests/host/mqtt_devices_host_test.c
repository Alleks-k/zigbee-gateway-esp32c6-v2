#include "gateway_mqtt_devices.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define GW "0011223344ff"
#define LAMP "0807060504030201"
#define LAMP_CONFIG "homeassistant/light/zigbee_gateway_" GW "/" LAMP "/config"
#define LAMP_STATE "zigbee_gateway/" GW "/" LAMP "/state"
#define LAMP_BRIGHTNESS "zigbee_gateway/" GW "/" LAMP "/brightness"
#define LAMP_AVAILABILITY "zigbee_gateway/" GW "/" LAMP "/availability"

/* The retained messages of a broker. */
typedef struct {
    char topic[GATEWAY_MQTT_TOPIC_SIZE];
    char payload[1280];
} message_t;

static message_t s_broker[64];
static int s_broker_count;
static int s_published;
static int s_fail_after = -1; /* -1: never */
static char s_last_topic[GATEWAY_MQTT_TOPIC_SIZE];

static const char *retained(const char *topic)
{
    for (int i = 0; i < s_broker_count; i++) {
        if (strcmp(s_broker[i].topic, topic) == 0) {
            return s_broker[i].payload;
        }
    }
    return NULL;
}

static bool broker_publish(void *ctx, const char *topic, const char *payload)
{
    (void)ctx;
    if (s_fail_after == 0) {
        return false;
    }
    if (s_fail_after > 0) {
        s_fail_after--;
    }
    s_published++;
    snprintf(s_last_topic, sizeof(s_last_topic), "%s", topic);
    int i = 0;
    while (i < s_broker_count && strcmp(s_broker[i].topic, topic) != 0) {
        i++;
    }
    if (payload[0] == '\0') {
        if (i < s_broker_count) {
            s_broker[i] = s_broker[--s_broker_count];
        }
        return true;
    }
    if (i == s_broker_count) {
        s_broker_count++;
    }
    snprintf(s_broker[i].topic, sizeof(s_broker[i].topic), "%s", topic);
    snprintf(s_broker[i].payload, sizeof(s_broker[i].payload), "%s", payload);
    return true;
}

static gateway_mqtt_devices_t connection(void)
{
    s_published = 0;
    s_fail_after = -1;
    return (gateway_mqtt_devices_t){.gateway_id = GW, .publish = broker_publish};
}

static void forget_broker(void)
{
    s_broker_count = 0;
}

static gateway_mqtt_device_t device(uint8_t first_byte, const char *name, gateway_on_off_state_t state)
{
    gateway_mqtt_device_t out = {.record = {.short_addr = 0x1234, .ieee_addr = {first_byte, 2, 3, 4, 5, 6, 7, 8}},
                                 .state = state};
    snprintf(out.record.name, sizeof(out.record.name), "%s", name);
    return out;
}

static void test_lamp_appears(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t lamp = device(1, "Кухня", GATEWAY_ON_OFF_ON);
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strcmp(retained(LAMP_STATE), "ON") == 0);
    assert(strcmp(retained(LAMP_AVAILABILITY), "online") == 0);
    assert(strcmp(retained(LAMP_CONFIG),
                  "{\"name\":null,\"unique_id\":\"zigbee_gateway_" GW "_" LAMP "\","
                  "\"state_topic\":\"" LAMP_STATE "\","
                  "\"command_topic\":\"zigbee_gateway/" GW "/" LAMP "/set\","
                  "\"availability\":[{\"topic\":\"zigbee_gateway/" GW "/status\"},"
                  "{\"topic\":\"" LAMP_AVAILABILITY "\"}],\"availability_mode\":\"all\","
                  "\"device\":{\"identifiers\":[\"zigbee_gateway_" GW "_" LAMP "\"],\"name\":\"Кухня\"},"
                  "\"origin\":{\"name\":\"Zigbee Gateway\"}}") == 0);

    s_published = 0;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_published == 0);

    lamp.state = GATEWAY_ON_OFF_OFF;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_published == 1 && strcmp(retained(LAMP_STATE), "OFF") == 0);
}

static void test_lamp_without_power(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t lamp = device(1, "Lamp", GATEWAY_ON_OFF_ON);
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    lamp.state = GATEWAY_ON_OFF_UNKNOWN;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strcmp(retained(LAMP_AVAILABILITY), "offline") == 0 && retained(LAMP_CONFIG));

    /* It comes back switched off: the new state must be there before the lamp is available. */
    lamp.state = GATEWAY_ON_OFF_OFF;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strcmp(retained(LAMP_STATE), "OFF") == 0 && strcmp(s_last_topic, LAMP_AVAILABILITY) == 0);
}

static void test_device_without_on_off_is_not_a_lamp(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t sensor = device(1, "Sensor", GATEWAY_ON_OFF_UNKNOWN);
    gateway_mqtt_devices_sync(&devices, &sensor, 1);
    assert(!retained(LAMP_CONFIG) && !retained(LAMP_STATE) && strcmp(retained(LAMP_AVAILABILITY), "offline") == 0);
}

static void test_rename_keeps_the_lamp(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t lamp = device(1, "Old", GATEWAY_ON_OFF_ON);
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    int before = s_broker_count;
    snprintf(lamp.record.name, sizeof(lamp.record.name), "New");
    lamp.record.short_addr = 0x4321;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_broker_count == before && strstr(retained(LAMP_CONFIG), "\"name\":\"New\""));
}

static void test_names_in_json(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t lamp = device(1, "a\"b\\c\n", GATEWAY_ON_OFF_ON);
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strstr(retained(LAMP_CONFIG), "\"name\":\"a\\\"b\\\\c\\u000a\"}"));

    /* 31 bytes hold 15 letters and half of the next one. */
    memcpy(lamp.record.name, "Світильниквітальнідалі", GATEWAY_DEVICE_NAME_MAX_LEN);
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strstr(retained(LAMP_CONFIG), "\"name\":\"Світильниквітал\"}"));

    snprintf(lamp.record.name, sizeof(lamp.record.name), "\xF0\x9F");
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strstr(retained(LAMP_CONFIG), "\"name\":\"" LAMP "\"}"));

    /* The longest possible message still fits. */
    memset(lamp.record.name, 1, GATEWAY_DEVICE_NAME_MAX_LEN);
    lamp.level = 100;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strstr(retained(LAMP_CONFIG), "\\u0001\"},\"origin\":{\"name\":\"Zigbee Gateway\"}}"));
}

static void test_lamp_with_brightness(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t lamp = device(1, "Lamp", GATEWAY_ON_OFF_ON);
    lamp.level = 100;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_published == 4 && strcmp(retained(LAMP_BRIGHTNESS), "100") == 0);
    assert(strstr(retained(LAMP_CONFIG), "/set\",\"brightness_state_topic\":\"" LAMP_BRIGHTNESS "\","
                                         "\"brightness_command_topic\":\"zigbee_gateway/" GW "/" LAMP "/set_brightness\","
                                         "\"brightness_scale\":254,\"availability\":["));
    lamp.level = 254;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_published == 5 && strcmp(retained(LAMP_BRIGHTNESS), "254") == 0);

    /* It returns with another brightness, which must be there before the lamp is available. */
    lamp.state = GATEWAY_ON_OFF_UNKNOWN;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_published == 6 && strstr(retained(LAMP_CONFIG), "brightness"));
    lamp.state = GATEWAY_ON_OFF_ON;
    lamp.level = 9;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(s_published == 8 && strcmp(retained(LAMP_BRIGHTNESS), "9") == 0);
    assert(strcmp(s_last_topic, LAMP_AVAILABILITY) == 0);

    gateway_mqtt_devices_sync(&devices, &lamp, 0);
    assert(s_broker_count == 0);
}

static void test_brightness_found_later(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t lamp = device(1, "Lamp", GATEWAY_ON_OFF_ON);
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(!strstr(retained(LAMP_CONFIG), "brightness") && !retained(LAMP_BRIGHTNESS));
    lamp.level = 100;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(strstr(retained(LAMP_CONFIG), "brightness") && retained(LAMP_BRIGHTNESS));
    /* The same address with firmware without brightness. */
    lamp.level = GATEWAY_LEVEL_NONE;
    gateway_mqtt_devices_sync(&devices, &lamp, 1);
    assert(!strstr(retained(LAMP_CONFIG), "brightness"));
}

static void test_brightness_commands(void)
{
    assert(gateway_mqtt_devices_parse_level("254x", 3) == 254);
    assert(gateway_mqtt_devices_parse_level("1", 1) == 1);
    const char *const bad[] = {"", "0", "255", "999", "1000", "-1", "12.5", "ON"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(gateway_mqtt_devices_parse_level(bad[i], strlen(bad[i])) == GATEWAY_LEVEL_NONE);
    }
}

static void test_on_after_a_brightness(void)
{
    const int64_t s = 1000000;
    const gateway_ieee_addr_t a = {1}, b = {2};
    gateway_mqtt_level_times_t times = {0};
    assert(gateway_mqtt_switch_needed(&times, a, true, s));
    /* As Home Assistant does for two lamps. */
    gateway_mqtt_level_sent(&times, b, 2 * s);
    gateway_mqtt_level_sent(&times, a, 2 * s);
    assert(!gateway_mqtt_switch_needed(&times, b, true, 2 * s + 1000));
    assert(!gateway_mqtt_switch_needed(&times, a, true, 2 * s + 1000));
    assert(gateway_mqtt_switch_needed(&times, a, true, 2 * s + 2000));

    gateway_mqtt_level_sent(&times, a, 3 * s);
    assert(gateway_mqtt_switch_needed(&times, a, false, 3 * s + 1000));
    assert(gateway_mqtt_switch_needed(&times, a, true, 3 * s + 2000));
    gateway_mqtt_level_sent(&times, a, 4 * s);
    assert(gateway_mqtt_switch_needed(&times, a, true, 5 * s));

    /* More lamps than places, for example after some were replaced. */
    for (int i = 0; i < 2 * GATEWAY_MAX_DEVICES; i++) {
        const gateway_ieee_addr_t lamp = {(uint8_t)(10 + i)};
        gateway_mqtt_level_sent(&times, lamp, 6 * s + i);
        gateway_mqtt_level_sent(&times, lamp, 6 * s + i);
    }
    for (int i = GATEWAY_MAX_DEVICES; i < 2 * GATEWAY_MAX_DEVICES; i++) {
        const gateway_ieee_addr_t lamp = {(uint8_t)(10 + i)};
        assert(!gateway_mqtt_switch_needed(&times, lamp, true, 6 * s + 100));
    }
}

static void test_deleted_lamp_disappears(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t list[2] = {device(1, "First", GATEWAY_ON_OFF_ON), device(9, "Second", GATEWAY_ON_OFF_OFF)};
    gateway_mqtt_devices_sync(&devices, list, 2);
    assert(s_broker_count == 6);

    /* The connection breaks in the middle of the removal: the next call completes it. */
    s_fail_after = 2;
    gateway_mqtt_devices_sync(&devices, &list[1], 1);
    assert(retained(LAMP_AVAILABILITY));
    s_fail_after = -1;
    gateway_mqtt_devices_sync(&devices, &list[1], 1);
    assert(s_broker_count == 3 && !retained(LAMP_AVAILABILITY) && !retained(LAMP_CONFIG));
}

static void test_lamp_deleted_without_connection(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t list[2] = {device(1, "First", GATEWAY_ON_OFF_ON), device(9, "Second", GATEWAY_ON_OFF_OFF)};
    gateway_mqtt_devices_sync(&devices, list, 2);

    devices = connection();
    gateway_mqtt_devices_sync(&devices, &list[1], 1);
    assert(retained(LAMP_CONFIG));
    gateway_mqtt_devices_remove_unknown(&devices, &list[1], 1, list[1].record.ieee_addr);
    assert(s_broker_count == 6);
    gateway_mqtt_devices_remove_unknown(&devices, &list[1], 1, list[0].record.ieee_addr);
    assert(s_broker_count == 3 && !retained(LAMP_CONFIG));
    assert(strcmp(s_last_topic, LAMP_AVAILABILITY) == 0);
}

static void test_failed_message_is_sent_later(void)
{
    gateway_mqtt_device_t lamp = device(1, "Lamp", GATEWAY_ON_OFF_ON);
    for (int sent = 0; sent < 3; sent++) {
        forget_broker();
        gateway_mqtt_devices_t devices = connection();
        s_fail_after = sent;
        gateway_mqtt_devices_sync(&devices, &lamp, 1);
        assert(s_broker_count == sent);
        s_fail_after = -1;
        gateway_mqtt_devices_sync(&devices, &lamp, 1);
        assert(s_broker_count == 3 && s_published == 3);
    }
}

static void test_full_list_is_replaced(void)
{
    forget_broker();
    gateway_mqtt_devices_t devices = connection();
    gateway_mqtt_device_t list[GATEWAY_MAX_DEVICES];
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < GATEWAY_MAX_DEVICES; i++) {
            list[i] = device((uint8_t)(100 * round + i), "Lamp", GATEWAY_ON_OFF_ON);
        }
        gateway_mqtt_devices_sync(&devices, list, GATEWAY_MAX_DEVICES);
        assert(s_broker_count == 3 * GATEWAY_MAX_DEVICES);
    }
}

static bool parse(const char *topic, const char *leaf, gateway_ieee_addr_t out)
{
    /* Without a terminator, as in the client. */
    char copy[128];
    size_t len = strlen(topic);
    memset(copy, 'x', sizeof(copy));
    memcpy(copy, topic, len);
    return gateway_mqtt_devices_parse_topic(copy, len, GW, leaf, out);
}

static void test_topics(void)
{
    const gateway_ieee_addr_t lamp = {1, 2, 3, 4, 5, 6, 7, 8};
    gateway_ieee_addr_t ieee = {0};
    assert(parse("zigbee_gateway/" GW "/" LAMP "/set", "set", ieee) && memcmp(ieee, lamp, sizeof(lamp)) == 0);
    assert(!parse("zigbee_gateway/" GW "/" LAMP "/state", "set", ieee));
    assert(!parse("zigbee_gateway/" GW "/" LAMP "/sets", "set", ieee));
    assert(!parse("zigbee_gateway/" GW "/080706050403020g/set", "set", ieee));
    assert(!parse("zigbee_gateway/" GW "/08070605040302/set", "set", ieee));
    assert(!parse("zigbee_gateway/001122334400/" LAMP "/set", "set", ieee));
    assert(!parse("", "set", ieee));
    assert(!gateway_mqtt_devices_parse_topic(NULL, 0, GW, "set", ieee));

    char filter[GATEWAY_MQTT_TOPIC_SIZE];
    gateway_mqtt_devices_filter(filter, sizeof(filter), GW, "set");
    assert(strcmp(filter, "zigbee_gateway/" GW "/+/set") == 0);
}

int main(void)
{
    test_lamp_appears();
    test_lamp_without_power();
    test_device_without_on_off_is_not_a_lamp();
    test_rename_keeps_the_lamp();
    test_names_in_json();
    test_lamp_with_brightness();
    test_brightness_found_later();
    test_brightness_commands();
    test_on_after_a_brightness();
    test_deleted_lamp_disappears();
    test_lamp_deleted_without_connection();
    test_failed_message_is_sent_later();
    test_full_list_is_replaced();
    test_topics();
    printf("Host tests passed: mqtt_devices_host_test\n");
    return 0;
}
