#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/event_groups.h"
#include "state_store.h"

struct wifi_runtime_ctx;

#if CONFIG_GATEWAY_SELF_TEST_APP
typedef struct {
    void (*net_platform_services_init)(struct wifi_runtime_ctx *ctx);
    esp_err_t (*wifi_sta_connect_and_wait)(struct wifi_runtime_ctx *ctx);
    esp_err_t (*wifi_start_fallback_ap)(struct wifi_runtime_ctx *ctx);
} wifi_init_ops_t;
#endif

typedef struct wifi_runtime_ctx {
    EventGroupHandle_t wifi_event_group;
    int retry_num;
    char active_ssid[33];
    bool ap_netif_created;
    esp_netif_t *ap_netif;
    bool fallback_ap_active;
    bool sta_connected;
    bool loaded_from_nvs;
    /* False only while the credentials are still the wifi_credentials.h placeholder. */
    bool has_credentials;
    /* Set before the start: open the access point even though a network is saved. */
    bool setup_mode;
    /* Set once the boot-time connection attempt is over; from then on the reconnect timer owns retries. */
    bool initial_connect_done;
    /* False until the driver has accepted the station settings. */
    bool sta_configured;
    /* The driver did not start at boot; the reconnect timer starts it. */
    bool driver_start_failed;
    esp_timer_handle_t reconnect_timer;
    uint32_t reconnect_attempt;
    int ap_client_count;
    gateway_state_handle_t gateway_state;
    struct wifi_service *wifi_service;
    struct system_service *system_service;
    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
#if CONFIG_GATEWAY_SELF_TEST_APP
    wifi_init_ops_t ops;
#endif
} wifi_runtime_ctx_t;
