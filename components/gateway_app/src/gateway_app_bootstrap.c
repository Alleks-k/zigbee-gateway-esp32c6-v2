#include "gateway_app.h"

#include "config_service.h"
#include "device_service.h"
#include "error_ring.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_app_runtime.h"
#include "gateway_events.h"
#include "gateway_mqtt.h"
#include "gateway_persistence_adapter.h"
#include "gateway_status_esp.h"
#include "gateway_update_check.h"
#include "gateway_zigbee_runtime.h"
#include "http_error.h"
#include "nvs.h"
#include "state_store.h"
#include "gateway_recovery_button.h"
#include "gateway_setup_mode.h"
#include "gateway_status_led.h"
#include "web_server.h"
#include "wifi_init.h"

static const char *TAG = "GATEWAY_APP";
static esp_event_handler_instance_t s_device_announce_handler = NULL;
static gateway_app_runtime_handles_t s_runtime_handles = {0};

static uint64_t gateway_app_now_ms_provider(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000);
}

uint64_t gateway_error_ring_now_ms_hook(void)
{
    return gateway_app_now_ms_provider();
}

bool http_error_map_provider_hook(esp_err_t err, int *out_http_status, const char **out_error_code)
{
    if (!out_http_status || !out_error_code) {
        return false;
    }

    switch (err) {
    case ESP_ERR_NVS_NOT_FOUND:
        *out_http_status = 404;
        *out_error_code = "not_found";
        return true;
    default:
        return false;
    }
}

static void gateway_app_device_announce_event_handler(void *arg,
                                                       esp_event_base_t event_base,
                                                       int32_t event_id,
                                                       void *event_data)
{
    device_service_handle_t device_service = (device_service_handle_t)arg;
    if (!device_service) {
        return;
    }
    if (event_base != GATEWAY_EVENT || event_id != GATEWAY_EVENT_DEVICE_ANNOUNCE || !event_data) {
        return;
    }

    gateway_device_announce_event_t *evt = (gateway_device_announce_event_t *)event_data;
    gateway_status_t status = device_service_add_with_ieee(device_service, evt->short_addr, evt->ieee_addr);
    if (status != GATEWAY_STATUS_OK) {
        ESP_LOGW(TAG, "Failed to persist announced device 0x%04x: %s",
                 evt->short_addr, esp_err_to_name(gateway_status_to_esp_err(status)));
    }
}

static void gateway_app_detach_device_events(void)
{
    if (!s_device_announce_handler) {
        return;
    }

    (void)esp_event_handler_instance_unregister(
        GATEWAY_EVENT, GATEWAY_EVENT_DEVICE_ANNOUNCE, s_device_announce_handler);
    s_device_announce_handler = NULL;
}

static esp_err_t gateway_app_attach_device_events(device_service_handle_t device_service)
{
    if (!device_service) {
        return ESP_ERR_INVALID_ARG;
    }

    return esp_event_handler_instance_register(
        GATEWAY_EVENT,
        GATEWAY_EVENT_DEVICE_ANNOUNCE,
        gateway_app_device_announce_event_handler,
        device_service,
        &s_device_announce_handler);
}

/*
 * A reset over USB-Serial/JTAG (flashing, opening the port) while Zigbee is running leaves the shared radio unable to
 * receive Wi-Fi. A software restart resets the radio as well. The next boot reports ESP_RST_SW, so this cannot loop.
 * A firmware on trial must not restart: that would discard it unchecked.
 */
static void gateway_app_recover_radio_after_usb_reset(void)
{
    if (esp_reset_reason() == ESP_RST_USB && !gateway_update_check_on_trial()) {
        ESP_LOGW(TAG, "Restarting once more: the radio may not work after a reset over USB");
        esp_restart();
    }
}

void gateway_app_start(void)
{
    gateway_app_recover_radio_after_usb_reset();
    ESP_ERROR_CHECK(gateway_update_check_start());

    ESP_ERROR_CHECK(gateway_status_to_esp_err(gateway_persistence_init()));
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    ESP_ERROR_CHECK(gateway_status_to_esp_err(config_service_init_or_migrate()));

    gateway_app_detach_device_events();
    gateway_app_runtime_destroy(&s_runtime_handles);
    ESP_ERROR_CHECK(gateway_app_runtime_create(&s_runtime_handles));
    gateway_state_set_now_ms_provider(s_runtime_handles.gateway_state, gateway_app_now_ms_provider);
    gateway_update_check_set_sources(s_runtime_handles.gateway_state, s_runtime_handles.zigbee_runtime);
    ESP_ERROR_CHECK(gateway_app_attach_device_events(s_runtime_handles.device_service));

    esp_err_t led_ret = gateway_status_led_start(&s_runtime_handles);
    if (led_ret != ESP_OK) {
        ESP_LOGW(TAG, "Status LED is unavailable: %s", esp_err_to_name(led_ret));
    }

    s_runtime_handles.wifi_runtime.setup_mode = gateway_setup_mode_take_request();

    esp_err_t button_ret = gateway_recovery_button_start(s_runtime_handles.gateway_state,
                                                         &s_runtime_handles.wifi_runtime);
    if (button_ret != ESP_OK) {
        ESP_LOGE(TAG, "BOOT button and automatic setup mode are unavailable: %s", esp_err_to_name(button_ret));
    }

    esp_err_t wifi_ret = wifi_init_sta_and_wait(&s_runtime_handles.wifi_runtime);
    if (wifi_ret != ESP_OK) {
        ESP_LOGW(TAG,
                 "Wi-Fi is not connected (%s). Continuing without it.",
                 esp_err_to_name(wifi_ret));
    }

    start_web_server(s_runtime_handles.ws_manager, s_runtime_handles.api_usecases);

    if (wifi_ap_only(&s_runtime_handles.wifi_runtime)) {
        /* One radio cannot serve an access point and a Zigbee coordinator together. */
        ESP_LOGW(TAG, "Access point mode: Zigbee is not started until the next normal start");
        return;
    }

    ESP_ERROR_CHECK(gateway_zigbee_runtime_start(s_runtime_handles.zigbee_runtime));
    gateway_status_led_expect_zigbee();

    esp_err_t mqtt_ret = gateway_mqtt_start(s_runtime_handles.device_service, s_runtime_handles.zigbee_service);
    if (mqtt_ret != ESP_OK) {
        ESP_LOGE(TAG, "MQTT is unavailable: %s", esp_err_to_name(mqtt_ret));
    }
}
