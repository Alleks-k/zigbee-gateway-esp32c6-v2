#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gateway_config_types.h"
#include "gateway_runtime_types.h"

/*
 * What Home Assistant sees of the devices (MQTT Discovery). Every message is retained:
 *   zigbee_gateway/<gateway>/<device>/availability         online, offline; exists for every device of the gateway
 *   zigbee_gateway/<gateway>/<device>/state                ON, OFF
 *   zigbee_gateway/<gateway>/<device>/brightness           1 to 254, only for lamps that have it
 *   homeassistant/light/zigbee_gateway_<gateway>/<device>/config
 * The last one makes Home Assistant show a lamp. It is sent once the device has reported an On/Off state, so a sensor
 * does not become a lamp. Commands (ON, OFF) come to zigbee_gateway/<gateway>/<device>/set,
 * the wanted brightness to .../set_brightness. To switch on with a brightness, Home Assistant sends it and then ON.
 * <device> is the IEEE address, so a lamp stays the same after a rename or with a new network address.
 */

#define GATEWAY_MQTT_GATEWAY_ID_LEN 12
#define GATEWAY_MQTT_TOPIC_SIZE 96

typedef struct {
    gateway_device_record_t record;
    gateway_on_off_state_t state;
    uint8_t level; /* GATEWAY_LEVEL_NONE: without brightness */
} gateway_mqtt_device_t;

/* Returns false if the message was not sent. */
typedef bool (*gateway_mqtt_publish_fn)(void *ctx, const char *topic, const char *payload);

typedef struct {
    gateway_ieee_addr_t ieee_addr;
    bool available;
    bool available_sent;
    gateway_on_off_state_t state_sent; /* GATEWAY_ON_OFF_UNKNOWN: none */
    uint8_t level_sent;                /* GATEWAY_LEVEL_NONE: none */
    bool config_sent;
    bool config_has_level;
    char name_sent[GATEWAY_DEVICE_NAME_MAX_LEN + 1];
} gateway_mqtt_sent_t;

/* What the broker has been told over the current connection. Zeroed for a new one, so that everything is sent again. */
typedef struct {
    char gateway_id[GATEWAY_MQTT_GATEWAY_ID_LEN + 1];
    gateway_mqtt_publish_fn publish;
    void *publish_ctx;
    int count;
    gateway_mqtt_sent_t sent[GATEWAY_MAX_DEVICES];
} gateway_mqtt_devices_t;

/* Sends what has changed since the last call. What could not be sent is tried again by the next call. */
void gateway_mqtt_devices_sync(gateway_mqtt_devices_t *devices, const gateway_mqtt_device_t *list, int count);
/*
 * For a device that the broker still remembers from an earlier connection: removes it from Home Assistant if it is no
 * longer in the list.
 */
void gateway_mqtt_devices_remove_unknown(gateway_mqtt_devices_t *devices, const gateway_mqtt_device_t *list, int count,
                                         const gateway_ieee_addr_t ieee_addr);

/* When each lamp was last given a brightness. Zeroed at first. */
typedef struct {
    struct {
        gateway_ieee_addr_t ieee_addr;
        int64_t at_us; /* 0: free */
    } lamps[GATEWAY_MAX_DEVICES];
} gateway_mqtt_level_times_t;

void gateway_mqtt_level_sent(gateway_mqtt_level_times_t *times, const gateway_ieee_addr_t ieee_addr, int64_t now_us);
/*
 * Whether ON or OFF has to be sent to the lamp. ON right after a brightness has not: the brightness has switched the
 * lamp on, and another command would make some lamps flicker.
 */
bool gateway_mqtt_switch_needed(gateway_mqtt_level_times_t *times, const gateway_ieee_addr_t ieee_addr, bool on,
                                int64_t now_us);
/* The brightness in a command, or GATEWAY_LEVEL_NONE if it is not one. The text has no '\0'. */
uint8_t gateway_mqtt_devices_parse_level(const char *text, size_t len);
/* "zigbee_gateway/<gateway>/+/<leaf>" */
void gateway_mqtt_devices_filter(char *out, size_t out_size, const char *gateway_id, const char *leaf);
/* Whether the topic is "zigbee_gateway/<gateway>/<device>/<leaf>", and of which device. The topic has no '\0'. */
bool gateway_mqtt_devices_parse_topic(const char *topic, size_t topic_len, const char *gateway_id, const char *leaf,
                                      gateway_ieee_addr_t out_ieee_addr);
