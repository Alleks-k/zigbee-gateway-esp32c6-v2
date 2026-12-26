#include "wifi_ap_fallback.h"
#include "ap_password.h"
#include "wifi_init.h"
#include "wifi_settings.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include <string.h>

static const char *TAG = "wifi_init";

static void warn_if_failed(esp_err_t ret, const char *what)
{
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Fallback AP: failed to set %s: %s", what, esp_err_to_name(ret));
    }
}

esp_err_t wifi_start_fallback_ap(wifi_runtime_ctx_t *ctx)
{
    if (!ctx->ap_netif_created) {
        ctx->ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
        if (!ctx->ap_netif) {
            ctx->ap_netif = esp_netif_create_default_wifi_ap();
        }
        if (!ctx->ap_netif) {
            ESP_LOGE(TAG, "Failed to create default Wi-Fi AP netif");
            return ESP_FAIL;
        }
        ctx->ap_netif_created = true;
    }

    uint8_t ap_mac[6] = {0};
    char fallback_ssid[33];
    ESP_RETURN_ON_ERROR(esp_read_mac(ap_mac, ESP_MAC_WIFI_SOFTAP), TAG, "Failed to read SoftAP MAC");
    snprintf(fallback_ssid, sizeof(fallback_ssid), "%s%02X%02X", WIFI_AP_FALLBACK_SSID_PREFIX, ap_mac[4], ap_mac[5]);

    wifi_config_t ap_cfg = {
        .ap = {
            .channel = WIFI_AP_FALLBACK_CHANNEL,
            .max_connection = WIFI_AP_FALLBACK_MAX_CONNECTIONS,
            .authmode = WIFI_AP_FALLBACK_AUTHMODE,
            .pmf_cfg = {
                .required = false,
            },
        },
    };

    strlcpy((char *)ap_cfg.ap.ssid, fallback_ssid, sizeof(ap_cfg.ap.ssid));
    strlcpy((char *)ap_cfg.ap.password, ap_password_get(), sizeof(ap_cfg.ap.password));
    ap_cfg.ap.ssid_len = strlen(fallback_ssid);

    esp_err_t stop_ret = esp_wifi_stop();
    if (stop_ret != ESP_OK && stop_ret != ESP_ERR_WIFI_NOT_INIT && stop_ret != ESP_ERR_WIFI_NOT_STARTED) {
        ESP_LOGW(TAG, "esp_wifi_stop returned: %s", esp_err_to_name(stop_ret));
    }

    /* Keep STA enabled when there is a network to return to; the reconnect timer in wifi_sta.c uses it. */
    wifi_mode_t mode = ctx->has_credentials ? WIFI_MODE_APSTA : WIFI_MODE_AP;
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(mode), TAG, "Failed to set AP mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg), TAG, "Failed to configure AP");

    /* Publish before start: Wi-Fi events may be handled before esp_wifi_start() returns. */
    ctx->ap_client_count = 0;
    ctx->sta_connected = false;
    ctx->fallback_ap_active = true;
    esp_err_t start_ret = esp_wifi_start();
    if (start_ret != ESP_OK) {
        ctx->fallback_ap_active = false;
        ESP_LOGE(TAG, "Failed to start fallback AP: %s", esp_err_to_name(start_ret));
        return start_ret;
    }
    /* The access point is up and usable: an error here must not count as a failed start. */
    warn_if_failed(esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N),
                   "protocol");
    warn_if_failed(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20), "bandwidth");
    if (WIFI_AP_FALLBACK_DISABLE_POWER_SAVE) {
        warn_if_failed(esp_wifi_set_ps(WIFI_PS_NONE), "power save");
    }
    wifi_state_store_update(ctx);

    esp_netif_ip_info_t ap_ip;
    if (ctx->ap_netif && esp_netif_get_ip_info(ctx->ap_netif, &ap_ip) == ESP_OK) {
        ESP_LOGW(TAG, "Fallback AP started: SSID=%s, PASS=%s, IP=" IPSTR,
                 fallback_ssid, ap_password_get(), IP2STR(&ap_ip.ip));
    } else {
        ESP_LOGW(TAG, "Fallback AP started: SSID=%s, PASS=%s, IP=192.168.4.1",
                 fallback_ssid, ap_password_get());
    }

    return ESP_OK;
}
