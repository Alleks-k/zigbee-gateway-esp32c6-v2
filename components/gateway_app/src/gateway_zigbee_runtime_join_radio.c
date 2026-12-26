#include "esp_ieee802154.h"
#include "gateway_zigbee_runtime_internal.h"
#include "sdkconfig.h"

/*
 * Wi-Fi and Zigbee share one radio, and Wi-Fi normally wins. Under heavy Wi-Fi traffic a joining device could not
 * exchange its key in the 15 seconds it has, and the stack removed it. Zigbee goes first only while a device joins:
 * with this priority the web page barely loads.
 */

/* A little longer than the key exchange may take, in case its end is never reported. */
#define MAX_EXCHANGE_MS 16000
/* The stack reports a device as authorized before it sends the last key message; the announcement and binding follow. */
#define AFTER_EXCHANGE_MS 5000
#define MAX_JOINING 4

#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE
static bool s_boosted;
static esp_ieee802154_coex_config_t s_normal;
/* Devices whose key exchange is not over yet. More at once are unlikely: the network closes after the first one. */
static uint16_t s_joining[MAX_JOINING];
static size_t s_joining_count;

static void restore_priority_cb(uint8_t param)
{
    (void)param;
    esp_ieee802154_set_coex_config(s_normal);
    s_boosted = false;
    s_joining_count = 0;
}

static void restore_priority_in(uint32_t delay_ms)
{
    esp_zb_scheduler_alarm_cancel(restore_priority_cb, 0);
    esp_zb_scheduler_alarm(restore_priority_cb, 0, delay_ms);
}

static size_t find_joining(uint16_t short_addr)
{
    size_t i = 0;
    while (i < s_joining_count && s_joining[i] != short_addr) {
        i++;
    }
    return i;
}

void join_radio_exchange_started(uint16_t short_addr)
{
    if (!s_boosted) {
        s_normal = esp_ieee802154_get_coex_config();
        esp_ieee802154_coex_config_t boosted = s_normal;
        boosted.txrx = IEEE802154_MIDDLE;
        esp_ieee802154_set_coex_config(boosted);
        s_boosted = true;
    }
    if (find_joining(short_addr) == s_joining_count && s_joining_count < MAX_JOINING) {
        s_joining[s_joining_count++] = short_addr;
    }
    restore_priority_in(MAX_EXCHANGE_MS);
}

void join_radio_exchange_ended(uint16_t short_addr)
{
    size_t i = find_joining(short_addr);
    if (i == s_joining_count) {
        return;
    }
    s_joining[i] = s_joining[--s_joining_count];
    if (s_joining_count == 0) {
        restore_priority_in(AFTER_EXCHANGE_MS);
    }
}
#else
void join_radio_exchange_started(uint16_t short_addr)
{
    (void)short_addr;
}

void join_radio_exchange_ended(uint16_t short_addr)
{
    (void)short_addr;
}
#endif
