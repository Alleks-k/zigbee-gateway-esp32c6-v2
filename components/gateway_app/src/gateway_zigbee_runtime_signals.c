#include <string.h>

#include "esp_coexist.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_zigbee_gateway.h"
#include "gateway_events.h"
#include "gateway_status_esp.h"
#include "gateway_zigbee_runtime_internal.h"
#include "zigbee_service.h"
#include <zcl/esp_zigbee_zcl_core.h>

static const char *TAG = "ZIGBEE_RUNTIME";
#define LIVE_LQI_REFRESH_MIN_INTERVAL_US (3 * 1000 * 1000)

static void bdb_start_top_level_commissioning_cb(uint8_t mode_mask)
{
    esp_zb_bdb_start_top_level_commissioning(mode_mask);
}

void refresh_lqi_from_live_event(gateway_zigbee_runtime_handle_t handle, const char *reason)
{
    if (!handle || !handle->zigbee_service) {
        return;
    }
    int64_t now_us = esp_timer_get_time();
    if ((now_us - handle->last_live_lqi_refresh_us) < LIVE_LQI_REFRESH_MIN_INTERVAL_US) {
        return;
    }
    handle->last_live_lqi_refresh_us = now_us;

    esp_err_t ret = zigbee_service_refresh_neighbor_lqi_from_table(handle->zigbee_service);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Live LQI refresh failed (%s): %s", reason, esp_err_to_name(ret));
        return;
    }
    (void)esp_event_post(GATEWAY_EVENT, GATEWAY_EVENT_LQI_STATE_CHANGED, NULL, 0, 0);
}

void gateway_state_publish(gateway_zigbee_runtime_handle_t handle, bool zigbee_started, bool factory_new)
{
    if (!handle || !handle->gateway_state) {
        ESP_LOGW(TAG, "Gateway state handle is not initialized");
        return;
    }

    gateway_network_state_t state = {
        .zigbee_started = zigbee_started,
        .factory_new = factory_new,
        .pan_id = 0,
        .channel = 0,
        .short_addr = 0,
    };

    if (zigbee_started) {
        state.pan_id = esp_zb_get_pan_id();
        state.channel = esp_zb_get_current_channel();
        state.short_addr = esp_zb_get_short_address();
    }

    esp_err_t ret = gateway_status_to_esp_err(gateway_state_set_network(handle->gateway_state, &state));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Failed to publish gateway state: %s", esp_err_to_name(ret));
    }
}

/*
 * Closing sends a broadcast, which takes one of the 16 places the stack has for requests. When many lamps announce
 * after a power cut, one broadcast for each would use up the places, so a closed network is not closed again.
 */
static void close_network(gateway_zigbee_runtime_handle_t handle)
{
    if (!handle->network_open) {
        return;
    }
    esp_err_t ret = esp_zb_bdb_close_network();
    if (ret == ESP_OK) {
        handle->network_open = false;
        ESP_LOGI(TAG, "Permit join closed");
    } else {
        ESP_LOGW(TAG, "Failed to close permit join: %s", esp_err_to_name(ret));
    }
}

void device_delete_request_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    gateway_zigbee_runtime_handle_t runtime = (gateway_zigbee_runtime_handle_t)arg;
    if (!runtime) {
        runtime = gateway_zigbee_runtime_get_active();
    }
    if (!runtime) {
        return;
    }
    if (event_base != GATEWAY_EVENT || event_id != GATEWAY_EVENT_DEVICE_DELETE_REQUEST || event_data == NULL) {
        return;
    }

    gateway_device_delete_request_event_t *evt = (gateway_device_delete_request_event_t *)event_data;
    esp_err_t ret = gateway_zigbee_runtime_lock(runtime);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Leave request for 0x%04x not sent: %s", evt->short_addr, esp_err_to_name(ret));
        return;
    }
    close_network(runtime);
    send_leave_command(evt->short_addr, evt->ieee_addr);
    esp_zb_lock_release();
}

void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal_struct)
{
    gateway_zigbee_runtime_handle_t runtime = gateway_zigbee_runtime_get_active();
    if (!runtime) {
        return;
    }

    uint32_t *p_sg_p = signal_struct->p_app_signal;
    esp_err_t err_status = signal_struct->esp_err_status;
    esp_zb_app_signal_type_t sig_type = *p_sg_p;

    switch (sig_type) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
        ESP_LOGI(TAG, "Zigbee stack initialized");
        gateway_state_publish(runtime, true, esp_zb_bdb_is_factory_new());
#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE
        esp_coex_wifi_i154_enable();
#endif
        esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION);
        break;

    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
        if (err_status == ESP_OK) {
            bool factory_new = esp_zb_bdb_is_factory_new();
            atomic_store(&runtime->network_up, !factory_new);
            ESP_LOGI(TAG, "Device started up. Factory new: %d", factory_new);
            gateway_state_publish(runtime, true, factory_new);
            on_off_poll_start(runtime);
            if (factory_new) {
                esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_FORMATION);
            } else {
                esp_zb_bdb_open_network(180);
            }
        } else {
            atomic_store(&runtime->network_up, false);
            ESP_LOGW(TAG, "Network not restored: %s", esp_err_to_name(err_status));
            esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_top_level_commissioning_cb, ESP_ZB_BDB_MODE_INITIALIZATION,
                                   1000);
        }
        break;

    case ESP_ZB_BDB_SIGNAL_FORMATION:
        if (err_status == ESP_OK) {
            atomic_store(&runtime->network_up, true);
            uint16_t pan_id = esp_zb_get_pan_id();
            uint8_t channel = esp_zb_get_current_channel();
            gateway_state_publish(runtime, true, esp_zb_bdb_is_factory_new());
            ESP_LOGI(TAG, "Formed network: PAN 0x%04hx, CH %d", pan_id, channel);
            esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_STEERING);
        } else {
            atomic_store(&runtime->network_up, false);
            ESP_LOGW(TAG, "Network not formed: %s", esp_err_to_name(err_status));
            esp_zb_scheduler_alarm((esp_zb_callback_t)bdb_start_top_level_commissioning_cb, ESP_ZB_BDB_MODE_NETWORK_FORMATION,
                                   1000);
        }
        break;

    case ESP_ZB_ZDO_SIGNAL_DEVICE_ANNCE: {
        esp_zb_zdo_signal_device_annce_params_t *params =
            (esp_zb_zdo_signal_device_annce_params_t *)esp_zb_app_signal_get_params(p_sg_p);
        ESP_LOGI(TAG, "New device joined: 0x%04hx", params->device_short_addr);
        gateway_device_announce_event_t evt = {
            .short_addr = params->device_short_addr,
        };
        memcpy(evt.ieee_addr, params->ieee_addr, sizeof(evt.ieee_addr));
        esp_err_t post_ret = esp_event_post(GATEWAY_EVENT, GATEWAY_EVENT_DEVICE_ANNOUNCE, &evt, sizeof(evt), 0);
        if (post_ret != ESP_OK) {
            ESP_LOGW(TAG, "Failed to post DEVICE_ANNOUNCE event: %s", esp_err_to_name(post_ret));
        }
        close_network(runtime);
        on_off_read_soon(runtime, params->device_short_addr, true);
        refresh_lqi_from_live_event(runtime, "device_announce");
        break;
    }

    case ESP_ZB_NWK_SIGNAL_PERMIT_JOIN_STATUS: {
        uint8_t seconds = err_status == ESP_OK ? *(const uint8_t *)esp_zb_app_signal_get_params(p_sg_p) : 0;
        ESP_LOGI(TAG, "Network open for %u s", seconds);
        runtime->network_open = seconds > 0;
        join_radio_network_open(seconds);
        break;
    }

    case ESP_ZB_ZDO_SIGNAL_DEVICE_UPDATE: {
        const esp_zb_zdo_signal_device_update_params_t *params =
            (const esp_zb_zdo_signal_device_update_params_t *)esp_zb_app_signal_get_params(p_sg_p);
        ESP_LOGI(TAG, "Device 0x%04hx updated: status %u", params->short_addr, params->status);
        /* A rejoin with an existing key has no exchange, and nothing would report its end. */
        if (params->status == ESP_ZB_ZDO_STANDARD_DEV_UNSECURED_JOIN) {
            join_radio_exchange_started(params->short_addr);
        } else if (params->status == ESP_ZB_ZDO_STANDARD_DEV_LEFT) {
            join_radio_exchange_ended(params->short_addr);
        }
        break;
    }

    case ESP_ZB_ZDO_SIGNAL_DEVICE_AUTHORIZED: {
        const esp_zb_zdo_signal_device_authorized_params_t *params =
            (const esp_zb_zdo_signal_device_authorized_params_t *)esp_zb_app_signal_get_params(p_sg_p);
        join_radio_exchange_ended(params->short_addr);
        if (params->authorization_status == 0) {
            ESP_LOGI(TAG, "Device 0x%04hx authorized", params->short_addr);
            atomic_fetch_add(&runtime->joined_count, 1);
        } else {
            /* The stack removes such a device from the network. */
            ESP_LOGW(TAG, "Device 0x%04hx not authorized: type %u, status %u", params->short_addr,
                     params->authorization_type, params->authorization_status);
        }
        break;
    }

    case ESP_ZB_ZDO_SIGNAL_LEAVE_INDICATION: {
        const esp_zb_zdo_signal_leave_indication_params_t *params =
            (const esp_zb_zdo_signal_leave_indication_params_t *)esp_zb_app_signal_get_params(p_sg_p);
        /* For a device connected directly to the gateway, this is the only signal that it left. */
        join_radio_exchange_ended(params->short_addr);
        ESP_LOGI(TAG, "Device 0x%04hx left the network", params->short_addr);
        break;
    }

    default:
        ESP_LOGI(TAG, "ZDO signal: 0x%x, status: %s", sig_type, esp_err_to_name(err_status));
        break;
    }
}

esp_err_t gateway_zigbee_runtime_action_handler(esp_zb_core_action_callback_id_t callback_id, const void *message)
{
    gateway_zigbee_runtime_handle_t runtime = gateway_zigbee_runtime_get_active();
    if (!runtime) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = ESP_OK;
    switch (callback_id) {
    case ESP_ZB_CORE_REPORT_ATTR_CB_ID: {
        esp_zb_zcl_report_attr_message_t *report = (esp_zb_zcl_report_attr_message_t *)message;
        if (report->cluster == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF &&
            report->attribute.id == ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID) {
            on_off_handle_value(runtime, &report->src_address, report->src_endpoint, &report->attribute, ZCL_REPORT);
        } else if (report->cluster == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL) {
            level_handle_value(runtime, &report->src_address, report->src_endpoint, &report->attribute, ZCL_REPORT);
        }
        refresh_lqi_from_live_event(runtime, "report_attr");
        break;
    }
    case ESP_ZB_CORE_CMD_READ_ATTR_RESP_CB_ID: {
        const esp_zb_zcl_cmd_read_attr_resp_message_t *resp = (const esp_zb_zcl_cmd_read_attr_resp_message_t *)message;
        bool level = resp->info.cluster == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL;
        if (!level && resp->info.cluster != ESP_ZB_ZCL_CLUSTER_ID_ON_OFF) {
            break;
        }
        for (const esp_zb_zcl_read_attr_resp_variable_t *var = resp->variables; var; var = var->next) {
            if (var->status != ESP_ZB_ZCL_STATUS_SUCCESS) {
                continue;
            }
            if (level) {
                level_handle_value(runtime, &resp->info.src_address, resp->info.src_endpoint, &var->attribute,
                                   resp->info.header.tsn);
            } else {
                on_off_handle_value(runtime, &resp->info.src_address, resp->info.src_endpoint, &var->attribute,
                                    resp->info.header.tsn);
            }
        }
        break;
    }
    case ESP_ZB_CORE_CMD_DEFAULT_RESP_CB_ID:
        break;
    default:
        break;
    }
    return ret;
}
