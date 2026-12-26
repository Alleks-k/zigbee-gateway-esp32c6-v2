#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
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
#define MAX_ENDPOINT 240
/*
 * The stack keeps an unanswered question for up to 65 s. When it has no room for another one, it loses a buffer for
 * good, so the number of open questions is limited here.
 */
#define QUESTION_KEPT_US (70 * 1000000LL)
/* One lost answer should not matter much; a device without power is asked rarely. */
#define SECOND_QUESTION_US (4 * 1000000LL)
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

#define ANY_PROFILE_ID 0xFFFF

static bool ask_endpoint(uint16_t short_addr, bool any_profile, uint8_t question);

/* The library reports the first matching endpoint. Without a match the status can be a success with endpoint 0xFF. */
static void match_done_cb(esp_zb_zdp_status_t status, uint16_t addr, uint8_t endpoint, void *ctx)
{
    (void)addr; /* valid only with a match */
    uint16_t short_addr = (uint16_t)((uintptr_t)ctx & 0xFFFF);
    bool any_profile = ((uintptr_t)ctx >> 16) & 1;
    uint8_t question = (uint8_t)((uintptr_t)ctx >> 24);
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (!handle) {
        return;
    }
    bool answered = status != ESP_ZB_ZDP_STATUS_TIMEOUT;
    if (answered) {
        handle->question_until_us[question] = 0;
    }
    on_off_poll_entry_t *entry = find_poll_entry(handle, short_addr);
    if (!entry || entry->endpoint_sure) {
        return;
    }
    if (status == ESP_ZB_ZDP_STATUS_SUCCESS && endpoint >= 1 && endpoint <= MAX_ENDPOINT) {
        entry->endpoint = endpoint;
        entry->endpoint_sure = true;
        ESP_LOGI(TAG, "Device 0x%04x has On/Off on endpoint %u", short_addr, endpoint);
    } else if (answered) {
        /* Older lamps have the On/Off server under another profile. */
        if (!any_profile && ask_endpoint(short_addr, true, question)) {
            return;
        }
        entry->endpoint = 0;
    }
    send_read(short_addr, on_off_endpoint(handle, short_addr));
}

static bool ask_endpoint(uint16_t short_addr, bool any_profile, uint8_t question)
{
    uint16_t cluster = ESP_ZB_ZCL_CLUSTER_ID_ON_OFF;
    esp_zb_zdo_match_desc_req_param_t req = {
        .dst_nwk_addr = short_addr,
        .addr_of_interest = short_addr,
        .profile_id = any_profile ? ANY_PROFILE_ID : ESP_ZB_AF_HA_PROFILE_ID,
        .num_in_clusters = 1,
        .cluster_list = &cluster,
    };
    int64_t *until = &gateway_zigbee_runtime_get_active()->question_until_us[question];
    *until = esp_timer_get_time() + QUESTION_KEPT_US;
    void *ctx = (void *)(((uintptr_t)question << 24) | ((uintptr_t)any_profile << 16) | short_addr);
    if (esp_zb_zdo_match_cluster(&req, match_done_cb, ctx) != ESP_OK) {
        *until = 0;
        return false;
    }
    return true;
}

static bool question_is_due(const on_off_poll_entry_t *entry, int64_t now)
{
    if (entry->endpoint_sure || entry->questions == 0) {
        return !entry->endpoint_sure;
    }
    return now - entry->asked_at_us >= (entry->questions == 1 ? SECOND_QUESTION_US : QUESTION_KEPT_US);
}

/* A free place for a question, or -1. */
static int free_question(gateway_zigbee_runtime_handle_t handle)
{
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < MAX_OPEN_QUESTIONS; i++) {
        if (handle->question_until_us[i] <= now) {
            return i;
        }
    }
    return -1;
}

/* Read the state. If the endpoint is not certain, ask for it first. */
static void request_state(gateway_zigbee_runtime_handle_t handle, on_off_poll_entry_t *entry)
{
    int64_t now = esp_timer_get_time();
    int question = question_is_due(entry, now) ? free_question(handle) : -1;
    if (question >= 0) {
        entry->asked_at_us = now;
        if (entry->questions < UINT8_MAX) {
            entry->questions++;
        }
        if (ask_endpoint(entry->short_addr, false, (uint8_t)question)) {
            return;
        }
    }
    send_read(entry->short_addr, on_off_endpoint(handle, entry->short_addr));
}

static void bind_done_cb(esp_zb_zdp_status_t status, void *ctx)
{
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (handle && status != ESP_ZB_ZDP_STATUS_TIMEOUT) {
        handle->question_until_us[(uintptr_t)ctx] = 0;
    }
    if (status != ESP_ZB_ZDP_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Bind request failed (0x%x), the state comes from polling", status);
    }
}

/*
 * Ask the device to report changes to the gateway: a binding says where to, the configuration says when.
 * Returns false if there is no free place for the request now.
 */
static bool set_up_reporting(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr, uint8_t endpoint)
{
    int question = free_question(handle);
    if (question < 0) {
        return false;
    }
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
        handle->question_until_us[question] = esp_timer_get_time() + QUESTION_KEPT_US;
        esp_zb_zdo_device_bind_req(&bind, bind_done_cb, (void *)(uintptr_t)question);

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
        return true;
    }
    return false;
}

static void read_soon_cb(uint8_t index)
{
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (handle && index < ON_OFF_POLL_ENTRIES && handle->on_off_poll[index].short_addr != 0) {
        request_state(handle, &handle->on_off_poll[index]);
    }
}

void on_off_read_soon(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr, bool joined)
{
    on_off_poll_entry_t *entry = poll_entry(handle, short_addr);
    if (!entry) {
        return;
    }
    if (joined) {
        /* It may have new firmware, but most likely the endpoint is the same. */
        *entry = (on_off_poll_entry_t){.short_addr = short_addr, .endpoint = entry->endpoint};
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
        if (entry->endpoint_sure) {
            entry->endpoint_sure = false;
            entry->questions = 0;
        }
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
    request_state(handle, entry);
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
    entry->endpoint_sure = true;
    entry->unanswered = 0;
    entry->responsive = true;
    if (!entry->reporting) {
        /* If it does not work now, the answer to the next poll brings another chance. */
        entry->reporting = set_up_reporting(handle, short_addr, src_endpoint);
    }
}
