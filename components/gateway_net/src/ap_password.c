#include "ap_password.h"

#include "bootloader_random.h"
#include "config_service.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_wifi_types.h"
#include "wifi_settings.h"

#include <stdbool.h>
#include <string.h>

static const char *TAG = "ap_password";
static char s_password[AP_PASSWORD_MAX_LEN + 1];

#ifdef WIFI_AP_FALLBACK_PASSWORD
_Static_assert(WIFI_AP_FALLBACK_AUTHMODE == WIFI_AUTH_OPEN ||
                   (sizeof(WIFI_AP_FALLBACK_PASSWORD) - 1 >= 8 &&
                    sizeof(WIFI_AP_FALLBACK_PASSWORD) - 1 <= AP_PASSWORD_MAX_LEN),
               "WIFI_AP_FALLBACK_PASSWORD must be 8 to 63 characters long");

/* Not stored, so removing the override brings back the board's own password. */
static void resolve_password(void)
{
    strlcpy(s_password, WIFI_AP_FALLBACK_PASSWORD, sizeof(s_password));
}
#else
static void resolve_password(void)
{
    bool found = false;
    gateway_status_t status = config_service_load_ap_password(s_password, sizeof(s_password), &found);
    if (status == GATEWAY_STATUS_OK && found) {
        return;
    }

    uint8_t random[AP_PASSWORD_RANDOM_LEN];
    bootloader_random_enable();
    esp_fill_random(random, sizeof(random));
    bootloader_random_disable();
    ap_password_format(random, s_password);
    ESP_LOGW(TAG, "New fallback AP password: %s", s_password);
    if (status != GATEWAY_STATUS_OK) {
        /* Do not overwrite a password that may become readable again. */
        ESP_LOGE(TAG, "Stored password is unreadable (%d), the new one lasts until reboot", (int)status);
        return;
    }
    status = config_service_save_ap_password(s_password);
    if (status != GATEWAY_STATUS_OK) {
        ESP_LOGE(TAG, "Failed to store the password (%d)", (int)status);
    }
}
#endif

void ap_password_prepare(void)
{
    resolve_password();
    config_service_set_active_ap_password(s_password);
}

const char *ap_password_get(void)
{
    return s_password;
}
