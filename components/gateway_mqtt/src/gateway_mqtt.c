#include "gateway_mqtt.h"

#include "config_service.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_mqtt_rules.h"
#include "mqtt_client.h"

#include <stdatomic.h>
#include <stdio.h>

/* A broker that disappeared without a word is noticed within about a minute. */
#define KEEPALIVE_S 30
#define RECONNECT_MS 10000
#define NETWORK_TIMEOUT_MS 5000
/* Only when the client could not be created, for example without free memory. */
#define RETRY_MS 30000

static const char *TAG = "MQTT";
static _Atomic(TaskHandle_t) s_task;
/* Of the current client, which may still use the previous settings. */
static _Atomic int s_state = GATEWAY_MQTT_OFF;
static atomic_uint s_changes;
static atomic_uint s_changes_applied;
static esp_mqtt_client_handle_t s_client; /* only the task below */
static char s_client_id[32];
static char s_status_topic[48];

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

/* Stopping a client can take seconds, so this is not done in the task that serves the page. */
static void mqtt_task(void *arg)
{
    (void)arg;
    /* Before the settings are read, so that no change is missed. */
    atomic_store(&s_task, xTaskGetCurrentTaskHandle());
    for (;;) {
        esp_err_t err = apply_settings();
        (void)ulTaskNotifyTake(pdTRUE, err == ESP_OK ? portMAX_DELAY : pdMS_TO_TICKS(RETRY_MS));
    }
}

esp_err_t gateway_mqtt_start(void)
{
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "MAC");
    char id[13];
    snprintf(id, sizeof(id), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_client_id, sizeof(s_client_id), "zigbee-gateway-%s", id);
    snprintf(s_status_topic, sizeof(s_status_topic), "zigbee_gateway/%s/status", id);

    return xTaskCreate(mqtt_task, "mqtt_settings", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void gateway_mqtt_settings_changed(void)
{
    TaskHandle_t task = atomic_load(&s_task);
    if (task) {
        atomic_fetch_add(&s_changes, 1);
        xTaskNotifyGive(task);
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
