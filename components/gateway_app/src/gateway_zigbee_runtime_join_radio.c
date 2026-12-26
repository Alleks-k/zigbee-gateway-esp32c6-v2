#include "esp_coex_i154.h"
#include "esp_ieee802154.h"
#include "esp_timer.h"
#include "gateway_zigbee_runtime_internal.h"
#include "sdkconfig.h"

/*
 * Wi-Fi and Zigbee share one radio, and Wi-Fi normally wins. Under heavy Wi-Fi traffic a joining device could not
 * exchange its key in the 15 seconds it has, and the stack removed it. Zigbee goes first only while a device joins:
 * with this priority the web page barely loads.
 *
 * A device that looks for the network is not known yet, and the gateway often did not hear it. While the network is
 * open, Zigbee and Wi-Fi therefore take turns: a device asks about once a second, and the page keeps loading.
 */

/* A little longer than the key exchange may take, in case its end is never reported. */
#define MAX_EXCHANGE_MS 16000
/* The stack reports a device as authorized before it sends the last key message; the announcement and binding follow. */
#define AFTER_EXCHANGE_MS 5000
#define MAX_JOINING 4
/* Longer turns make Wi-Fi lose packets instead of only delaying them. */
#define ZIGBEE_TURN_MS 60
#define WIFI_TURN_MS 60

#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE
static bool s_boosted;
static esp_ieee802154_coex_config_t s_normal;
/* Devices whose key exchange is not over yet. More at once are unlikely: the network closes after the first one. */
static uint16_t s_joining[MAX_JOINING];
static size_t s_joining_count;
static bool s_exchange;
static bool s_zigbee_turn;
static int64_t s_open_until_us;

static void update_priority(void)
{
    bool boost = s_exchange || s_zigbee_turn;
    if (boost == s_boosted) {
        return;
    }
    if (boost) {
        s_normal = esp_ieee802154_get_coex_config();
    }
    esp_ieee802154_coex_config_t config = s_normal;
    if (boost) {
        config.txrx = IEEE802154_MIDDLE;
    }
    esp_ieee802154_set_coex_config(config);
    /* The driver uses the new value from the next frame on, but the radio may be waiting for one right now. */
    esp_coex_ieee802154_txrx_pti_set(config.txrx);
    s_boosted = boost;
}

static void next_turn_cb(uint8_t param)
{
    (void)param;
    s_zigbee_turn = !s_zigbee_turn && esp_timer_get_time() < s_open_until_us;
    update_priority();
    if (s_zigbee_turn || esp_timer_get_time() < s_open_until_us) {
        esp_zb_scheduler_alarm(next_turn_cb, 0, s_zigbee_turn ? ZIGBEE_TURN_MS : WIFI_TURN_MS);
    }
}

void join_radio_network_open(uint8_t seconds)
{
    esp_zb_scheduler_alarm_cancel(next_turn_cb, 0);
    s_open_until_us = esp_timer_get_time() + (int64_t)seconds * 1000000;
    s_zigbee_turn = false;
    next_turn_cb(0);
}

static void restore_priority_cb(uint8_t param)
{
    (void)param;
    s_exchange = false;
    s_joining_count = 0;
    update_priority();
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
    s_exchange = true;
    update_priority();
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
void join_radio_network_open(uint8_t seconds)
{
    (void)seconds;
}

void join_radio_exchange_started(uint16_t short_addr)
{
    (void)short_addr;
}

void join_radio_exchange_ended(uint16_t short_addr)
{
    (void)short_addr;
}
#endif
