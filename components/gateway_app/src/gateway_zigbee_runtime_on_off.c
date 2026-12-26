#include <string.h>

#include "esp_log.h"
#include "esp_zigbee_gateway.h"
#include "gateway_zigbee_runtime_internal.h"
#include <zcl/esp_zigbee_zcl_core.h>

/*
 * Keeps the On/Off state of the devices current. Devices report changes on their own once reporting is set up; the
 * gateway also polls, because some devices do not report and one without power cannot say so.
 */

static const char *TAG = "ZIGBEE_ON_OFF";

/* Used until the device has told its endpoint, and for devices that cannot. */
#define DEFAULT_ENDPOINT 1
/* One device slot per tick, so each device is asked every 30 s with 10 slots. */
#define POLL_TICK_MS 3000
#define POLL_FIRST_ROUND_TICK_MS 500
/* Devices that do not answer after joining, such as sensors, are asked only every tenth round. */
#define UNRESPONSIVE_ROUND_INTERVAL 10
/* After this many polls in a row without an answer the state is unknown. */
#define MAX_UNANSWERED 3
#define READ_AFTER_COMMAND_MS 400
#define READ_AFTER_JOIN_MS 1500
#define REPORT_MAX_INTERVAL_S 300

static bool device_in_list(const zb_device_t *devices, int count, uint16_t short_addr)
{
    for (int i = 0; i < count; i++) {
        if (devices[i].short_addr == short_addr) {
            return true;
        }
    }
    return false;
}

static on_off_poll_entry_t *find_poll_entry(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr)
{
    for (int i = 0; i < ON_OFF_POLL_ENTRIES && short_addr != 0; i++) {
        if (handle->on_off_poll[i].short_addr == short_addr) {
            return &handle->on_off_poll[i];
        }
    }
    return NULL;
}

uint8_t on_off_endpoint(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr)
{
    const on_off_poll_entry_t *entry = find_poll_entry(handle, short_addr);
    return entry && entry->endpoint != 0 ? entry->endpoint : DEFAULT_ENDPOINT;
}

/* As find_poll_entry(), but starts a new entry if there is none. */
static on_off_poll_entry_t *poll_entry(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr)
{
    on_off_poll_entry_t *found = find_poll_entry(handle, short_addr);
    if (found || short_addr == 0) {
        return found;
    }

    zb_device_t devices[MAX_DEVICES];
    int count = device_service_get_snapshot(handle->device_service, devices, MAX_DEVICES);
    for (int i = 0; i < ON_OFF_POLL_ENTRIES; i++) {
        on_off_poll_entry_t *entry = &handle->on_off_poll[i];
        if (entry->short_addr == 0 || !device_in_list(devices, count, entry->short_addr)) {
            *entry = (on_off_poll_entry_t){.short_addr = short_addr};
            return entry;
        }
    }
    return NULL;
}

static void send_read(uint16_t short_addr, uint8_t endpoint)
{
    uint16_t attribute = ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID;
    esp_zb_zcl_read_attr_cmd_t req = {
        .zcl_basic_cmd = {
            .dst_addr_u.addr_short = short_addr,
            .dst_endpoint = endpoint,
            .src_endpoint = ESP_ZB_GATEWAY_ENDPOINT,
        },
        .address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        .clusterID = ESP_ZB_ZCL_CLUSTER_ID_ON_OFF,
        .attr_number = 1,
        .attr_field = &attribute,
    };
    esp_zb_zcl_read_attr_cmd_req(&req);
}

/* Called once for every matching endpoint, or with an error if there is none or the device does not answer. */
static void match_done_cb(esp_zb_zdp_status_t status, uint16_t addr, uint8_t endpoint, void *ctx)
{
    (void)addr; /* not valid after an error */
    uint16_t short_addr = (uint16_t)(uintptr_t)ctx;
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    on_off_poll_entry_t *entry = handle ? find_poll_entry(handle, short_addr) : NULL;
    if (!entry || entry->endpoint != 0) {
        /* The first endpoint counts. */
        return;
    }
    if (status == ESP_ZB_ZDP_STATUS_SUCCESS) {
        entry->endpoint = endpoint;
        ESP_LOGI(TAG, "Device 0x%04x has On/Off on endpoint %u", short_addr, endpoint);
    }
    send_read(short_addr, on_off_endpoint(handle, short_addr));
}

/* Read the state. If the endpoint is not known yet, ask for it first. */
static void request_state(const on_off_poll_entry_t *entry)
{
    if (entry->endpoint != 0) {
        send_read(entry->short_addr, entry->endpoint);
        return;
    }
    uint16_t cluster = ESP_ZB_ZCL_CLUSTER_ID_ON_OFF;
    esp_zb_zdo_match_desc_req_param_t req = {
        .dst_nwk_addr = entry->short_addr,
        .addr_of_interest = entry->short_addr,
        .profile_id = ESP_ZB_AF_HA_PROFILE_ID,
        .num_in_clusters = 1,
        .cluster_list = &cluster,
    };
    if (esp_zb_zdo_match_cluster(&req, match_done_cb, (void *)(uintptr_t)entry->short_addr) != ESP_OK) {
        send_read(entry->short_addr, DEFAULT_ENDPOINT);
    }
}

static void bind_done_cb(esp_zb_zdp_status_t status, void *ctx)
{
    (void)ctx;
    if (status != ESP_ZB_ZDP_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Bind request failed (0x%x), the state comes from polling", status);
    }
}

/* Ask the device to report changes to the gateway: a binding says where to, the configuration says when. */
static void set_up_reporting(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr, uint8_t endpoint)
{
    zb_device_t devices[MAX_DEVICES];
    int count = device_service_get_snapshot(handle->device_service, devices, MAX_DEVICES);
    for (int i = 0; i < count; i++) {
        if (devices[i].short_addr != short_addr) {
            continue;
        }
        esp_zb_zdo_bind_req_param_t bind = {
            .src_endp = endpoint,
            .cluster_id = ESP_ZB_ZCL_CLUSTER_ID_ON_OFF,
            .dst_addr_mode = ESP_ZB_ZDO_BIND_DST_ADDR_MODE_64_BIT_EXTENDED,
            .dst_endp = ESP_ZB_GATEWAY_ENDPOINT,
            .req_dst_addr = short_addr,
        };
        memcpy(bind.src_address, devices[i].ieee_addr, sizeof(bind.src_address));
        esp_zb_get_long_address(bind.dst_address_u.addr_long);
        esp_zb_zdo_device_bind_req(&bind, bind_done_cb, NULL);

        esp_zb_zcl_config_report_record_t record = {
            .direction = ESP_ZB_ZCL_REPORT_DIRECTION_SEND,
            .attributeID = ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
            .attrType = ESP_ZB_ZCL_ATTR_TYPE_BOOL,
            .min_interval = 0,
            .max_interval = REPORT_MAX_INTERVAL_S,
            .reportable_change = NULL,
        };
        esp_zb_zcl_config_report_cmd_t report = {
            .zcl_basic_cmd = {
                .dst_addr_u.addr_short = short_addr,
                .dst_endpoint = endpoint,
                .src_endpoint = ESP_ZB_GATEWAY_ENDPOINT,
            },
            .address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
            .clusterID = ESP_ZB_ZCL_CLUSTER_ID_ON_OFF,
            .record_number = 1,
            .record_field = &record,
        };
        esp_zb_zcl_config_report_cmd_req(&report);
        return;
    }
}

static void read_soon_cb(uint8_t index)
{
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (handle && index < ON_OFF_POLL_ENTRIES && handle->on_off_poll[index].short_addr != 0) {
        request_state(&handle->on_off_poll[index]);
    }
}

void on_off_read_soon(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr, bool joined)
{
    on_off_poll_entry_t *entry = poll_entry(handle, short_addr);
    if (!entry) {
        return;
    }
    if (joined) {
        *entry = (on_off_poll_entry_t){.short_addr = short_addr};
    }
    uint8_t index = (uint8_t)(entry - handle->on_off_poll);
    esp_zb_scheduler_alarm_cancel(read_soon_cb, index);
    esp_zb_scheduler_alarm(read_soon_cb, index, joined ? READ_AFTER_JOIN_MS : READ_AFTER_COMMAND_MS);
}

static void poll_tick_cb(uint8_t param)
{
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (!handle) {
        return;
    }
    uint32_t tick = handle->on_off_poll_tick++;
    bool first_round = tick < MAX_DEVICES;
    esp_zb_scheduler_alarm(poll_tick_cb, param, first_round ? POLL_FIRST_ROUND_TICK_MS : POLL_TICK_MS);

    zb_device_t devices[MAX_DEVICES];
    int count = device_service_get_snapshot(handle->device_service, devices, MAX_DEVICES);
    int slot = (int)(tick % MAX_DEVICES);
    if (slot >= count) {
        return;
    }
    on_off_poll_entry_t *entry = poll_entry(handle, devices[slot].short_addr);
    if (!entry) {
        return;
    }
    if (entry->unanswered >= MAX_UNANSWERED) {
        /* The state can be known even if the device has not answered since it joined: it may have lost power again. */
        if (device_service_get_on_off(handle->device_service, entry->short_addr) != GATEWAY_ON_OFF_UNKNOWN) {
            ESP_LOGW(TAG, "Device 0x%04x stopped answering", entry->short_addr);
            (void)device_service_set_on_off(handle->device_service, entry->short_addr, GATEWAY_ON_OFF_UNKNOWN);
        }
        if (!entry->responsive && (tick / MAX_DEVICES) % UNRESPONSIVE_ROUND_INTERVAL != 0) {
            return;
        }
    } else {
        entry->unanswered++;
    }
    request_state(entry);
}

void on_off_poll_start(gateway_zigbee_runtime_handle_t handle)
{
    if (!handle->on_off_poll_running) {
        handle->on_off_poll_running = true;
        esp_zb_scheduler_alarm(poll_tick_cb, 0, POLL_FIRST_ROUND_TICK_MS);
    }
}

void on_off_handle_value(gateway_zigbee_runtime_handle_t handle, const esp_zb_zcl_addr_t *src, uint8_t src_endpoint,
                         const esp_zb_zcl_attribute_t *attribute)
{
    if (src->addr_type != ESP_ZB_ZCL_ADDR_TYPE_SHORT || src_endpoint != on_off_endpoint(handle, src->u.short_addr) ||
        attribute->id != ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID || attribute->data.type != ESP_ZB_ZCL_ATTR_TYPE_BOOL ||
        !attribute->data.value) {
        return;
    }
    uint16_t short_addr = src->u.short_addr;
    gateway_on_off_state_t state = *(const uint8_t *)attribute->data.value ? GATEWAY_ON_OFF_ON : GATEWAY_ON_OFF_OFF;
    bool changed = device_service_get_on_off(handle->device_service, short_addr) != state;
    if (device_service_set_on_off(handle->device_service, short_addr, state) != GATEWAY_STATUS_OK) {
        return;
    }
    if (changed) {
        ESP_LOGI(TAG, "Device 0x%04x is %s", short_addr, state == GATEWAY_ON_OFF_ON ? "ON" : "OFF");
    }
    on_off_poll_entry_t *entry = poll_entry(handle, short_addr);
    if (!entry) {
        return;
    }
    entry->endpoint = src_endpoint;
    entry->unanswered = 0;
    if (!entry->responsive) {
        entry->responsive = true;
        set_up_reporting(handle, short_addr, src_endpoint);
    }
}
