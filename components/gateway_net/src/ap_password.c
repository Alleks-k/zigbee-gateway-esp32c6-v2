#include "ap_password.h"

#include "bootloader_random.h"
#include "config_service.h"
#include "esp_log.h"
#include "esp_random.h"
#include "wifi_settings.h"

#include <stdbool.h>
#include <string.h>

static const char *TAG = "ap_password";
static char s_password[AP_PASSWORD_MAX_LEN + 1];

void ap_password_prepare(void)
{
    char stored[AP_PASSWORD_MAX_LEN + 1] = {0};
    bool found = false;
    gateway_status_t status = config_service_load_ap_password(stored, sizeof(stored), &found);

#ifdef WIFI_AP_FALLBACK_PASSWORD
    /* Stored too, so that the web page shows the password that is really in use. */
    strlcpy(s_password, WIFI_AP_FALLBACK_PASSWORD, sizeof(s_password));
    if (status == GATEWAY_STATUS_OK && found && strcmp(stored, s_password) == 0) {
        return;
    }
#else
    if (status == GATEWAY_STATUS_OK && found) {
        strlcpy(s_password, stored, sizeof(s_password));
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
#endif

    status = config_service_save_ap_password(s_password);
    if (status != GATEWAY_STATUS_OK) {
        ESP_LOGE(TAG, "Failed to store the password (%d)", (int)status);
    }
}

const char *ap_password_get(void)
{
    return s_password;
}
