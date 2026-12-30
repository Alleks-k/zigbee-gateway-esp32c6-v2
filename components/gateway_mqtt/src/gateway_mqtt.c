#include "gateway_mqtt.h"

#include "config_service.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "gateway_events.h"
#include "gateway_mqtt_devices.h"
#include "gateway_mqtt_rules.h"
#include "mqtt_client.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* A broker that disappeared without a word is noticed within about a minute. */
#define KEEPALIVE_S 30
#define RECONNECT_MS 10000
#define NETWORK_TIMEOUT_MS 5000
/* Only when the client could not be created, for example without free memory. */
#define RETRY_MS 30000
/* A notice about a changed device can get lost when the system is busy. */
#define DEVICES_CHECK_MS 30000
/* Devices that the broker remembers. The rest is cleaned up after the next connection. */
#define REMEMBERED_QUEUE_LEN 32
/* Home Assistant sends ON right after a brightness. */
#define ON_AFTER_LEVEL_US 1000000

static const char *TAG = "MQTT";
static _Atomic(TaskHandle_t) s_task;
/* Of the current client, which may still use the previous settings. */
static _Atomic int s_state = GATEWAY_MQTT_OFF;
static atomic_uint s_changes;
static atomic_uint s_changes_applied;
static esp_mqtt_client_handle_t s_client; /* only the task below */
static char s_client_id[32];
static char s_status_topic[48];
static device_service_handle_t s_device_service;
static zigbee_service_handle_t s_zigbee_service;
static atomic_uint s_connections; /* how many times the broker has been connected */
static QueueHandle_t s_remembered; /* gateway_ieee_addr_t */
static gateway_mqtt_devices_t s_devices; /* only the task below */
/* The last lamp that was given a brightness, and when; only the client's task */
static uint16_t s_level_addr = GATEWAY_SHORT_ADDR_NONE;
static int64_t s_level_at_us;
static unsigned s_devices_connection; /* to which s_devices belongs; only the task below */

static void wake_task(void)
{
    TaskHandle_t task = atomic_load(&s_task);
    if (task) {
        xTaskNotifyGive(task);
    }
}

static void set_state(gateway_mqtt_state_t state)
{
    if (atomic_exchange(&s_state, (int)state) != (int)state) {
        ESP_LOGI(TAG, "State %d", (int)state);
    }
}

static void on_event(gateway_mqtt_event_t event)
{
    set_state(gateway_mqtt_next_state((gateway_mqtt_state_t)atomic_load(&s_state), event));
}

static gateway_mqtt_event_t error_event(const esp_mqtt_error_codes_t *error)
{
    if (error->error_type != MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
        return GATEWAY_MQTT_EVENT_NETWORK_ERROR;
    }
    return error->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME ||
                   error->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED
               ? GATEWAY_MQTT_EVENT_BAD_LOGIN
               : GATEWAY_MQTT_EVENT_REFUSED;
}

static int get_devices(gateway_mqtt_device_t out[MAX_DEVICES])
{
    zb_device_t records[MAX_DEVICES];
    gateway_on_off_state_t states[MAX_DEVICES];
    uint8_t levels[MAX_DEVICES];
    int count = device_service_get_saved(s_device_service, records, states, levels, MAX_DEVICES);
    for (int i = 0; i < count; i++) {
        out[i] = (gateway_mqtt_device_t){.record = records[i], .state = states[i], .level = levels[i]};
    }
    return count;
}

static uint16_t short_addr_of(const gateway_ieee_addr_t ieee_addr)
{
    zb_device_t records[MAX_DEVICES];
    int count = device_service_get_snapshot(s_device_service, records, MAX_DEVICES);
    for (int i = 0; i < count; i++) {
        if (memcmp(records[i].ieee_addr, ieee_addr, sizeof(gateway_ieee_addr_t)) == 0) {
            return records[i].short_addr;
        }
    }
    ESP_LOGW(TAG, "Command for an unknown device");
    return GATEWAY_SHORT_ADDR_NONE;
}

/* Home Assistant shows the new state when the lamp has reported it. */
static void on_command(const gateway_ieee_addr_t ieee_addr, const char *data, int len)
{
    bool on = len == 2 && memcmp(data, "ON", 2) == 0;
    if (!on && !(len == 3 && memcmp(data, "OFF", 3) == 0)) {
        ESP_LOGW(TAG, "Unknown command");
        return;
    }
    uint16_t short_addr = short_addr_of(ieee_addr);
    if (short_addr == GATEWAY_SHORT_ADDR_NONE) {
        return;
    }
    bool after_level = short_addr == s_level_addr && esp_timer_get_time() - s_level_at_us < ON_AFTER_LEVEL_US;
    s_level_addr = GATEWAY_SHORT_ADDR_NONE;
    if (on && after_level) {
        /* The brightness has switched the lamp on. Another command would make some lamps flicker. */
        return;
    }
    esp_err_t err = zigbee_service_send_on_off(s_zigbee_service, short_addr, ZIGBEE_ENDPOINT_AUTO, on);
    ESP_LOGI(TAG, "Command for 0x%04x: %s, %s", short_addr, on ? "ON" : "OFF", esp_err_to_name(err));
}

static void on_level_command(const gateway_ieee_addr_t ieee_addr, const char *data, int len)
{
    uint8_t level = gateway_mqtt_devices_parse_level(data, (size_t)len);
    if (level == GATEWAY_LEVEL_NONE) {
        ESP_LOGW(TAG, "Unknown brightness");
        return;
    }
    uint16_t short_addr = short_addr_of(ieee_addr);
    if (short_addr == GATEWAY_SHORT_ADDR_NONE) {
        return;
    }
    esp_err_t err = zigbee_service_send_level(s_zigbee_service, short_addr, level);
    s_level_addr = err == ESP_OK ? short_addr : GATEWAY_SHORT_ADDR_NONE;
    s_level_at_us = esp_timer_get_time();
    ESP_LOGI(TAG, "Brightness for 0x%04x: %u, %s", short_addr, level, esp_err_to_name(err));
}

static void on_message(const esp_mqtt_event_t *event)
{
    /* The messages for the gateway are short; a longer one comes in parts. */
    if (event->data_len != event->total_data_len || event->data_len == 0) {
        return;
    }
    size_t topic_len = (size_t)event->topic_len;
    gateway_ieee_addr_t ieee_addr;
    if (gateway_mqtt_devices_parse_topic(event->topic, topic_len, s_devices.gateway_id, "set", ieee_addr)) {
        /* A retained command is an old one, sent again after every connection. */
        if (!event->retain) {
            on_command(ieee_addr, event->data, event->data_len);
        }
    } else if (gateway_mqtt_devices_parse_topic(event->topic, topic_len, s_devices.gateway_id, "set_brightness",
                                                ieee_addr)) {
        if (!event->retain) {
            on_level_command(ieee_addr, event->data, event->data_len);
        }
    } else if (event->retain && gateway_mqtt_devices_parse_topic(event->topic, topic_len, s_devices.gateway_id,
                                                                 "availability", ieee_addr)) {
        if (xQueueSend(s_remembered, ieee_addr, 0) == pdTRUE) {
            wake_task();
        }
    }
}

static void subscribe(esp_mqtt_client_handle_t client, const char *leaf)
{
    char filter[GATEWAY_MQTT_TOPIC_SIZE];
    gateway_mqtt_devices_filter(filter, sizeof(filter), s_devices.gateway_id, leaf);
    if (esp_mqtt_client_subscribe_single(client, filter, 0) < 0) {
        ESP_LOGW(TAG, "Not subscribed to %s", leaf);
    }
}

static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)base;
    const esp_mqtt_event_t *event = (const esp_mqtt_event_t *)event_data;
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        on_event(GATEWAY_MQTT_EVENT_CONNECTED);
        /* If this fails, the client reports the broken connection from inside the call. */
        (void)esp_mqtt_client_publish(event->client, s_status_topic, "online", 0, 1, 1);
        subscribe(event->client, "set");
        subscribe(event->client, "set_brightness");
        subscribe(event->client, "availability");
        atomic_fetch_add(&s_connections, 1);
        wake_task();
        break;
    case MQTT_EVENT_DATA:
        on_message(event);
        break;
    case MQTT_EVENT_ERROR:
        /* A refused subscription does not break the connection. */
        if (event->error_handle->error_type != MQTT_ERROR_TYPE_SUBSCRIBE_FAILED) {
            on_event(error_event(event->error_handle));
        }
        break;
    case MQTT_EVENT_DISCONNECTED:
        on_event(GATEWAY_MQTT_EVENT_DISCONNECTED);
        break;
    default:
        break;
    }
}

static void disconnect(void)
{
    if (!s_client) {
        return;
    }
    /*
     * The broker sends the last will only when a connection breaks, not after a proper goodbye. Not only when connected:
     * an attempt that is running may still succeed, and this waits for it. Without a connection nothing is sent.
     */
    (void)esp_mqtt_client_publish(s_client, s_status_topic, "offline", 0, 0, 1);
    /* Waits for the client's own task, so no event of the old connection comes after this. */
    (void)esp_mqtt_client_destroy(s_client);
    s_client = NULL;
}

static esp_err_t connect_with(const gateway_mqtt_settings_t *settings)
{
    const esp_mqtt_client_config_t config = {
        .broker.address = {
            .hostname = settings->host,
            .port = settings->port,
            .transport = MQTT_TRANSPORT_OVER_TCP,
        },
        .credentials = {
            .client_id = s_client_id,
            .username = settings->username[0] ? settings->username : NULL,
            .authentication.password = settings->password[0] ? settings->password : NULL,
        },
        .session = {
            .keepalive = KEEPALIVE_S,
            .last_will = {.topic = s_status_topic, .msg = "offline", .qos = 1, .retain = 1},
        },
        .network = {
            .reconnect_timeout_ms = RECONNECT_MS,
            .timeout_ms = NETWORK_TIMEOUT_MS,
        },
    };
    s_client = esp_mqtt_client_init(&config);
    ESP_RETURN_ON_FALSE(s_client, ESP_ERR_NO_MEM, TAG, "init");
    ESP_RETURN_ON_ERROR(esp_mqtt_client_register_event(s_client, MQTT_EVENT_ANY, mqtt_event_handler, NULL), TAG,
                        "events");
    return esp_mqtt_client_start(s_client);
}

static void begin(gateway_mqtt_state_t state, unsigned change)
{
    set_state(state);
    atomic_store(&s_changes_applied, change);
}

static esp_err_t apply_settings(void)
{
    /* Before the settings are read: a change made after this is applied by the next call. */
    const unsigned change = atomic_load(&s_changes);
    disconnect();

    gateway_mqtt_settings_t settings;
    gateway_status_t status = config_service_get_mqtt_settings(&settings);
    if (status != GATEWAY_STATUS_OK) {
        ESP_LOGE(TAG, "Settings are not readable: %d", (int)status);
        begin(GATEWAY_MQTT_OFF, change);
        return ESP_FAIL;
    }
    if (!settings.enabled) {
        begin(GATEWAY_MQTT_OFF, change);
        return ESP_OK;
    }

    begin(GATEWAY_MQTT_CONNECTING, change);
    esp_err_t err = connect_with(&settings);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Client is not started: %s", esp_err_to_name(err));
        disconnect();
        set_state(GATEWAY_MQTT_UNREACHABLE);
    }
    return err;
}

/*
 * QoS 0: a message is lost only together with the connection, and the next one starts with everything. With QoS 1 an
 * old state, sent again after a new connection, could replace a newer one.
 */
static bool publish_retained(void *ctx, const char *topic, const char *payload)
{
    (void)ctx;
    return esp_mqtt_client_publish(s_client, topic, payload, 0, 0, 1) >= 0;
}

static void sync_devices(void)
{
    if (!s_client || atomic_load(&s_state) != GATEWAY_MQTT_CONNECTED) {
        return;
    }
    unsigned connection = atomic_load(&s_connections);
    if (connection != s_devices_connection) {
        s_devices_connection = connection;
        s_devices.count = 0;
    }
    static gateway_mqtt_device_t list[MAX_DEVICES];
    int count = get_devices(list);
    gateway_mqtt_devices_sync(&s_devices, list, count);
    /* After the sync: a device deleted from now on is in s_devices, one deleted earlier is not in the list. */
    gateway_ieee_addr_t ieee_addr;
    while (xQueueReceive(s_remembered, ieee_addr, 0) == pdTRUE) {
        gateway_mqtt_devices_remove_unknown(&s_devices, list, count, ieee_addr);
    }
}

static void on_devices_changed(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)base;
    (void)event_id;
    (void)event_data;
    wake_task();
}

/* Stopping a client and publishing can take seconds, so this is not done in the tasks that report a change. */
static void mqtt_task(void *arg)
{
    (void)arg;
    /* Before the settings are read, so that no change is missed. */
    atomic_store(&s_task, xTaskGetCurrentTaskHandle());
    esp_err_t err = apply_settings();
    for (;;) {
        sync_devices();
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(err == ESP_OK ? DEVICES_CHECK_MS : RETRY_MS));
        if (err != ESP_OK || atomic_load(&s_changes) != atomic_load(&s_changes_applied)) {
            err = apply_settings();
        }
    }
}

esp_err_t gateway_mqtt_start(device_service_handle_t device_service, zigbee_service_handle_t zigbee_service)
{
    ESP_RETURN_ON_FALSE(device_service && zigbee_service, ESP_ERR_INVALID_ARG, TAG, "handles");
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "MAC");
    char *id = s_devices.gateway_id;
    snprintf(id, sizeof(s_devices.gateway_id), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_client_id, sizeof(s_client_id), "zigbee-gateway-%s", id);
    snprintf(s_status_topic, sizeof(s_status_topic), "zigbee_gateway/%s/status", id);

    s_device_service = device_service;
    s_zigbee_service = zigbee_service;
    s_devices.publish = publish_retained;
    s_remembered = xQueueCreate(REMEMBERED_QUEUE_LEN, sizeof(gateway_ieee_addr_t));
    ESP_RETURN_ON_FALSE(s_remembered, ESP_ERR_NO_MEM, TAG, "queue");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(GATEWAY_EVENT, GATEWAY_EVENT_DEVICE_LIST_CHANGED, on_devices_changed,
                                                   NULL), TAG, "device events");

    return xTaskCreate(mqtt_task, "mqtt_settings", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void gateway_mqtt_settings_changed(void)
{
    if (atomic_load(&s_task)) {
        atomic_fetch_add(&s_changes, 1);
        wake_task();
    }
}

gateway_mqtt_state_t gateway_mqtt_get_state(void)
{
    /* Closing the old connection takes seconds; its state says nothing about the new settings. */
    if (atomic_load(&s_changes) != atomic_load(&s_changes_applied)) {
        return GATEWAY_MQTT_CONNECTING;
    }
    return (gateway_mqtt_state_t)atomic_load(&s_state);
}
