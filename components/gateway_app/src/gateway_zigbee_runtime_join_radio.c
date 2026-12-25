#include "esp_ieee802154.h"
#include "gateway_zigbee_runtime_internal.h"
#include "sdkconfig.h"

/*
 * Wi-Fi and Zigbee share one radio, and Wi-Fi normally wins. Under heavy Wi-Fi traffic a joining device could not
 * exchange its key in the 15 seconds it has, and the stack removed it. Zigbee goes first during that exchange only,
 * which usually takes a fraction of a second: with this priority the web page barely loads.
 */

/* A little longer than the exchange may take, in case its end is never reported. */
#define MAX_BOOST_MS 16000

#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE
static bool s_boosted;
static esp_ieee802154_coex_config_t s_normal;

static void boost_timeout_cb(uint8_t param)
{
    (void)param;
    join_radio_boost_end();
}

void join_radio_boost_begin(void)
{
    if (!s_boosted) {
        s_normal = esp_ieee802154_get_coex_config();
        esp_ieee802154_coex_config_t boosted = s_normal;
        boosted.txrx = IEEE802154_MIDDLE;
        esp_ieee802154_set_coex_config(boosted);
        s_boosted = true;
    }
    esp_zb_scheduler_alarm_cancel(boost_timeout_cb, 0);
    esp_zb_scheduler_alarm(boost_timeout_cb, 0, MAX_BOOST_MS);
}

void join_radio_boost_end(void)
{
    if (s_boosted) {
        esp_ieee802154_set_coex_config(s_normal);
        s_boosted = false;
        esp_zb_scheduler_alarm_cancel(boost_timeout_cb, 0);
    }
}
#else
void join_radio_boost_begin(void) {}
void join_radio_boost_end(void) {}
#endif
