#include <string.h>

#include "esp_log.h"
#include "esp_zigbee_gateway.h"
#include "freertos/FreeRTOS.h"
#include "gateway_status_esp.h"
#include "gateway_zigbee_runtime_internal.h"

static const char *TAG = "ZIGBEE_RUNTIME";

/* The SDK lock exists only once the stack has been initialized, so check the started flag first. */
esp_err_t gateway_zigbee_runtime_lock(gateway_zigbee_runtime_handle_t handle)
{
    if (!handle || !handle->gateway_state) {
        return ESP_ERR_INVALID_STATE;
    }
    gateway_network_state_t state = {0};
    esp_err_t ret = gateway_status_to_esp_err(gateway_state_get_network(handle->gateway_state, &state));
    if (ret != ESP_OK) {
        return ret;
    }
    if (!state.zigbee_started) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_zb_lock_acquire(pdMS_TO_TICKS(2000)) ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool gateway_zigbee_runtime_network_works(gateway_zigbee_runtime_handle_t handle)
{
    if (!handle || !atomic_load(&handle->network_up) || gateway_zigbee_runtime_lock(handle) != ESP_OK) {
        return false;
    }
    esp_zb_lock_release();
    return true;
}

gateway_zigbee_runtime_view_t gateway_zigbee_runtime_get_view(gateway_zigbee_runtime_handle_t handle)
{
    if (!handle) {
        return (gateway_zigbee_runtime_view_t){0};
    }
    return (gateway_zigbee_runtime_view_t){
        .network_up = atomic_load(&handle->network_up),
        .network_open = atomic_load(&handle->network_open),
        .joined_count = atomic_load(&handle->joined_count),
    };
}

static esp_err_t zigbee_runtime_send_on_off(uint16_t short_addr, uint8_t endpoint, uint8_t on_off)
{
    gateway_zigbee_runtime_handle_t runtime = gateway_zigbee_runtime_get_active();
    esp_err_t ret = gateway_zigbee_runtime_lock(runtime);
    if (ret != ESP_OK) {
        return ret;
    }
    send_on_off_command(short_addr, endpoint == ZIGBEE_ENDPOINT_AUTO ? on_off_endpoint(runtime, short_addr) : endpoint,
                        on_off);
    on_off_read_soon(runtime, short_addr, false);
    esp_zb_lock_release();
    return ESP_OK;
}

static esp_err_t zigbee_runtime_send_level(uint16_t short_addr, uint8_t level)
{
    gateway_zigbee_runtime_handle_t runtime = gateway_zigbee_runtime_get_active();
    esp_err_t ret = gateway_zigbee_runtime_lock(runtime);
    if (ret != ESP_OK) {
        return ret;
    }
    esp_zb_zcl_move_to_level_cmd_t cmd_req = {
        .zcl_basic_cmd = {
            .dst_addr_u.addr_short = short_addr,
            .dst_endpoint = on_off_endpoint(runtime, short_addr),
            .src_endpoint = ESP_ZB_GATEWAY_ENDPOINT,
        },
        .address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        .level = level,
        .transition_time = 0,
    };
    esp_zb_zcl_level_move_to_level_with_onoff_cmd_req(&cmd_req);
    on_off_read_soon(runtime, short_addr, false);
    esp_zb_lock_release();
    return ESP_OK;
}

static esp_err_t zigbee_runtime_delete_device(uint16_t short_addr)
{
    gateway_zigbee_runtime_handle_t runtime = gateway_zigbee_runtime_get_active();
    if (!runtime || !runtime->device_service) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Refuse up front if the leave request could not be sent. Not held across the NVS write. */
    esp_err_t ret = gateway_zigbee_runtime_lock(runtime);
    if (ret != ESP_OK) {
        return ret;
    }
    esp_zb_lock_release();
    return gateway_status_to_esp_err(device_service_delete(runtime->device_service, short_addr));
}

static esp_err_t zigbee_runtime_rename_device(uint16_t short_addr, const char *new_name)
{
    if (!new_name) {
        return ESP_ERR_INVALID_ARG;
    }
    gateway_zigbee_runtime_handle_t runtime = gateway_zigbee_runtime_get_active();
    if (!runtime || !runtime->device_service) {
        return ESP_ERR_INVALID_STATE;
    }
    return gateway_status_to_esp_err(device_service_update_name(runtime->device_service, short_addr, new_name));
}

static const zigbee_service_runtime_ops_t s_zigbee_runtime_ops = {
    .send_on_off = zigbee_runtime_send_on_off,
    .send_level = zigbee_runtime_send_level,
    .delete_device = zigbee_runtime_delete_device,
    .rename_device = zigbee_runtime_rename_device,
};

const zigbee_service_runtime_ops_t *gateway_zigbee_runtime_get_ops(void)
{
    return &s_zigbee_runtime_ops;
}

void send_on_off_command(uint16_t short_addr, uint8_t endpoint, uint8_t on_off)
{
    esp_zb_zcl_on_off_cmd_t cmd_req = {
        .zcl_basic_cmd = {
            .dst_addr_u.addr_short = short_addr,
            .dst_endpoint = endpoint,
            .src_endpoint = ESP_ZB_GATEWAY_ENDPOINT,
        },
        .address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        .on_off_cmd_id = on_off ? ESP_ZB_ZCL_CMD_ON_OFF_ON_ID : ESP_ZB_ZCL_CMD_ON_OFF_OFF_ID,
    };
    esp_zb_zcl_on_off_cmd_req(&cmd_req);
}

void send_leave_command(uint16_t short_addr, esp_zb_ieee_addr_t ieee_addr)
{
    esp_zb_zdo_mgmt_leave_req_param_t leave_req;
    memset(&leave_req, 0, sizeof(esp_zb_zdo_mgmt_leave_req_param_t));

    leave_req.dst_nwk_addr = short_addr;
    memcpy(leave_req.device_address, ieee_addr, sizeof(esp_zb_ieee_addr_t));
    leave_req.remove_children = false;
    leave_req.rejoin = false;

    ESP_LOGI(TAG, "Sending Leave Request to 0x%04x", short_addr);
    esp_zb_zdo_device_leave_req(&leave_req, NULL, NULL);
}
