#include "gateway_mqtt_devices.h"

#include <stdio.h>
#include <string.h>

#define IEEE_TEXT_LEN 16
/* A control character takes six: \u0000. */
#define NAME_JSON_SIZE (GATEWAY_DEVICE_NAME_MAX_LEN * 6 + 1)
#define BRIGHTNESS_JSON_SIZE 256
#define CONFIG_JSON_SIZE 1280
/* Home Assistant sends ON right after a brightness, for several lamps first every brightness and then every ON. */
#define ON_AFTER_LEVEL_US 1000000

/* As it is printed on devices: the most significant byte first. */
static void ieee_to_text(const gateway_ieee_addr_t ieee_addr, char out[IEEE_TEXT_LEN + 1])
{
    for (int i = 0; i < 8; i++) {
        snprintf(out + i * 2, 3, "%02x", ieee_addr[7 - i]);
    }
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool ieee_from_text(const char *text, gateway_ieee_addr_t out)
{
    for (int i = 0; i < 8; i++) {
        int high = hex_digit(text[i * 2]);
        int low = hex_digit(text[i * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        out[7 - i] = (uint8_t)(high << 4 | low);
    }
    return true;
}

/* Length of the valid UTF-8 character at the start of the text, or 0. */
static size_t utf8_char_len(const unsigned char *text)
{
    size_t len = text[0] < 0x80 ? 1 : (text[0] >= 0xC2 && text[0] < 0xE0) ? 2 : (text[0] & 0xF0) == 0xE0 ? 3
                 : (text[0] >= 0xF0 && text[0] < 0xF5) ? 4 : 0;
    for (size_t i = 1; i < len; i++) {
        if ((text[i] & 0xC0) != 0x80) {
            return 0;
        }
    }
    if ((text[0] == 0xE0 && text[1] < 0xA0) || (text[0] == 0xED && text[1] > 0x9F) ||
        (text[0] == 0xF0 && text[1] < 0x90) || (text[0] == 0xF4 && text[1] > 0x8F)) {
        return 0;
    }
    return len;
}

/* A long name is saved cut, maybe in the middle of a letter. Home Assistant ignores a message with such a rest. */
static void name_to_json(const char *name, char out[NAME_JSON_SIZE])
{
    size_t used = 0;
    const unsigned char *text = (const unsigned char *)name;
    while (*text) {
        size_t len = utf8_char_len(text);
        if (len == 0) {
            text++;
            continue;
        }
        if (*text < 0x20 || *text == 0x7F) {
            used += (size_t)snprintf(out + used, NAME_JSON_SIZE - used, "\\u%04x", *text);
        } else {
            if (*text == '"' || *text == '\\') {
                out[used++] = '\\';
            }
            memcpy(out + used, text, len);
            used += len;
        }
        text += len;
    }
    out[used] = '\0';
}

static void device_topic(char *out, size_t out_size, const char *gateway_id, const char *device, const char *leaf)
{
    snprintf(out, out_size, "zigbee_gateway/%s/%s/%s", gateway_id, device, leaf);
}

static bool publish(const gateway_mqtt_devices_t *devices, const char *device, const char *leaf, const char *payload)
{
    char topic[GATEWAY_MQTT_TOPIC_SIZE];
    device_topic(topic, sizeof(topic), devices->gateway_id, device, leaf);
    return devices->publish(devices->publish_ctx, topic, payload);
}

static bool publish_config(const gateway_mqtt_devices_t *devices, const char *device, const char *payload)
{
    char topic[GATEWAY_MQTT_TOPIC_SIZE];
    snprintf(topic, sizeof(topic), "homeassistant/light/zigbee_gateway_%s/%s/config", devices->gateway_id, device);
    return devices->publish(devices->publish_ctx, topic, payload);
}

static bool send_config(const gateway_mqtt_devices_t *devices, const char *device, const char *name, bool has_level)
{
    static char json[CONFIG_JSON_SIZE]; /* one task publishes */
    char name_json[NAME_JSON_SIZE];
    name_to_json(name, name_json);
    const char *gateway = devices->gateway_id;
    char brightness[BRIGHTNESS_JSON_SIZE] = "";
    if (has_level) {
        snprintf(brightness, sizeof(brightness),
                 "\"brightness_state_topic\":\"zigbee_gateway/%s/%s/brightness\","
                 "\"brightness_command_topic\":\"zigbee_gateway/%s/%s/set_brightness\","
                 "\"brightness_scale\":%d,",
                 gateway, device, gateway, device, GATEWAY_LEVEL_MAX);
    }
    /* The entity has no name of its own, so Home Assistant calls it like the device. */
    int len = snprintf(json, sizeof(json),
                       "{\"name\":null,"
                       "\"unique_id\":\"zigbee_gateway_%s_%s\","
                       "\"state_topic\":\"zigbee_gateway/%s/%s/state\","
                       "\"command_topic\":\"zigbee_gateway/%s/%s/set\",%s"
                       "\"availability\":[{\"topic\":\"zigbee_gateway/%s/status\"},"
                       "{\"topic\":\"zigbee_gateway/%s/%s/availability\"}],"
                       "\"availability_mode\":\"all\","
                       "\"device\":{\"identifiers\":[\"zigbee_gateway_%s_%s\"],\"name\":\"%s\"},"
                       "\"origin\":{\"name\":\"Zigbee Gateway\"}}",
                       gateway, device, gateway, device, gateway, device, brightness, gateway, gateway, device, gateway,
                       device, name_json[0] ? name_json : device);
    return len > 0 && (size_t)len < sizeof(json) && publish_config(devices, device, json);
}

/* An empty retained message deletes the previous one. The availability goes last: it is what a later cleanup finds. */
static bool send_removal(const gateway_mqtt_devices_t *devices, const gateway_ieee_addr_t ieee_addr)
{
    char device[IEEE_TEXT_LEN + 1];
    ieee_to_text(ieee_addr, device);
    return publish_config(devices, device, "") && publish(devices, device, "state", "") &&
           publish(devices, device, "brightness", "") && publish(devices, device, "availability", "");
}

static bool in_list(const gateway_mqtt_device_t *list, int count, const gateway_ieee_addr_t ieee_addr)
{
    for (int i = 0; i < count; i++) {
        if (memcmp(list[i].record.ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t)) == 0) {
            return true;
        }
    }
    return false;
}

static gateway_mqtt_sent_t *sent_entry(gateway_mqtt_devices_t *devices, const gateway_ieee_addr_t ieee_addr)
{
    for (int i = 0; i < devices->count; i++) {
        if (memcmp(devices->sent[i].ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t)) == 0) {
            return &devices->sent[i];
        }
    }
    if (devices->count >= GATEWAY_MAX_DEVICES) {
        return NULL;
    }
    gateway_mqtt_sent_t *entry = &devices->sent[devices->count++];
    memset(entry, 0, sizeof(*entry));
    memcpy(entry->ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t));
    return entry;
}

static void sync_device(gateway_mqtt_devices_t *devices, const gateway_mqtt_device_t *device)
{
    gateway_mqtt_sent_t *sent = sent_entry(devices, device->record.ieee_addr);
    if (!sent) {
        return;
    }
    char id[IEEE_TEXT_LEN + 1];
    ieee_to_text(sent->ieee_addr, id);

    /* The state before the availability: a lamp that returns must not show its old state. */
    if (device->state != GATEWAY_ON_OFF_UNKNOWN && device->state != sent->state_sent &&
        publish(devices, id, "state", device->state == GATEWAY_ON_OFF_ON ? "ON" : "OFF")) {
        sent->state_sent = device->state;
    }
    bool available = device->state != GATEWAY_ON_OFF_UNKNOWN;
    char level[4];
    snprintf(level, sizeof(level), "%u", device->level);
    if (available && device->level != GATEWAY_LEVEL_NONE && device->level != sent->level_sent &&
        publish(devices, id, "brightness", level)) {
        sent->level_sent = device->level;
    }
    if ((!sent->available_sent || sent->available != available) &&
        publish(devices, id, "availability", available ? "online" : "offline")) {
        sent->available = available;
        sent->available_sent = true;
    }
    /*
     * A device that has not answered since this connection was made may be a sensor. If it is a lamp, the broker still
     * has its earlier message, and a new name is sent when it answers.
     */
    bool is_lamp = sent->config_sent || available;
    bool has_level = device->level != GATEWAY_LEVEL_NONE;
    if (is_lamp && (!sent->config_sent || sent->config_has_level != has_level ||
                    strcmp(sent->name_sent, device->record.name) != 0) &&
        send_config(devices, id, device->record.name, has_level)) {
        snprintf(sent->name_sent, sizeof(sent->name_sent), "%s", device->record.name);
        sent->config_sent = true;
        sent->config_has_level = has_level;
    }
}

void gateway_mqtt_devices_sync(gateway_mqtt_devices_t *devices, const gateway_mqtt_device_t *list, int count)
{
    /* First, so that there is a free entry for every device in the list. */
    for (int i = devices->count - 1; i >= 0; i--) {
        if (!in_list(list, count, devices->sent[i].ieee_addr) && send_removal(devices, devices->sent[i].ieee_addr)) {
            devices->sent[i] = devices->sent[--devices->count];
        }
    }
    for (int i = 0; i < count; i++) {
        sync_device(devices, &list[i]);
    }
}

void gateway_mqtt_devices_remove_unknown(gateway_mqtt_devices_t *devices, const gateway_mqtt_device_t *list, int count,
                                         const gateway_ieee_addr_t ieee_addr)
{
    if (!in_list(list, count, ieee_addr)) {
        (void)send_removal(devices, ieee_addr);
    }
}

void gateway_mqtt_level_sent(gateway_mqtt_level_times_t *times, const gateway_ieee_addr_t ieee_addr, int64_t now_us)
{
    int oldest = 0;
    for (int i = 0; i < GATEWAY_MAX_DEVICES; i++) {
        if (times->lamps[i].at_us != 0 &&
            memcmp(times->lamps[i].ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t)) == 0) {
            oldest = i;
            break;
        }
        if (times->lamps[i].at_us < times->lamps[oldest].at_us) {
            oldest = i;
        }
    }
    memcpy(times->lamps[oldest].ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t));
    times->lamps[oldest].at_us = now_us;
}

bool gateway_mqtt_switch_needed(gateway_mqtt_level_times_t *times, const gateway_ieee_addr_t ieee_addr, bool on,
                                int64_t now_us)
{
    for (int i = 0; i < GATEWAY_MAX_DEVICES; i++) {
        if (times->lamps[i].at_us != 0 &&
            memcmp(times->lamps[i].ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t)) == 0) {
            bool after_level = now_us - times->lamps[i].at_us < ON_AFTER_LEVEL_US;
            times->lamps[i].at_us = 0;
            return !(on && after_level);
        }
    }
    return true;
}

uint8_t gateway_mqtt_devices_parse_level(const char *text, size_t len)
{
    int level = 0;
    for (size_t i = 0; i < len; i++) {
        if (len > 3 || text[i] < '0' || text[i] > '9') {
            return GATEWAY_LEVEL_NONE;
        }
        level = level * 10 + (text[i] - '0');
    }
    return level <= GATEWAY_LEVEL_MAX ? (uint8_t)level : GATEWAY_LEVEL_NONE;
}

void gateway_mqtt_devices_filter(char *out, size_t out_size, const char *gateway_id, const char *leaf)
{
    device_topic(out, out_size, gateway_id, "+", leaf);
}

bool gateway_mqtt_devices_parse_topic(const char *topic, size_t topic_len, const char *gateway_id, const char *leaf,
                                      gateway_ieee_addr_t out_ieee_addr)
{
    char prefix[GATEWAY_MQTT_TOPIC_SIZE];
    size_t prefix_len = (size_t)snprintf(prefix, sizeof(prefix), "zigbee_gateway/%s/", gateway_id);
    size_t leaf_len = strlen(leaf);
    if (!topic || topic_len != prefix_len + IEEE_TEXT_LEN + 1 + leaf_len || memcmp(topic, prefix, prefix_len) != 0) {
        return false;
    }
    const char *device = topic + prefix_len;
    return device[IEEE_TEXT_LEN] == '/' && memcmp(device + IEEE_TEXT_LEN + 1, leaf, leaf_len) == 0 &&
           ieee_from_text(device, out_ieee_addr);
}
