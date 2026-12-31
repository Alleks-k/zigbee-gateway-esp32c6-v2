#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_zigbee_gateway.h"
#include "gateway_zigbee_runtime_internal.h"
#include <zcl/esp_zigbee_zcl_core.h>

/*
 * Keeps the On/Off state and the brightness of the devices current. Devices report changes on their own once reporting
 * is set up; the gateway also polls, because some devices do not report and one without power cannot say so.
 *
 * Messages can arrive seconds late and out of order. A report has no number to tell this, so it only makes the gateway
 * read the value, and an answer counts only if nothing has happened since the question.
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
/* The stack repeats a lost answer only after seconds; asking again is faster. */
#define READ_AGAIN_MS 1000
/* More reads than this are not on the way at once; the transaction numbers start over after 256 requests. */
#define MAX_READ_AGE 100
#define REPORT_MAX_INTERVAL_S 300
/* A lamp that changes its brightness slowly would otherwise report every step. */
#define LEVEL_REPORT_MIN_INTERVAL_S 1
/* A device that answers about On/Off but this many times not about the brightness has none. It is asked rarely then. */
#define LEVEL_MAX_UNANSWERED 3
#define LEVEL_RETRY_US (300 * 1000000LL)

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

static bool answer_is_wanted(const zcl_reads_t *reads, uint8_t tsn)
{
    return reads->open && (uint8_t)(tsn - reads->first) <= (uint8_t)(reads->last - reads->first);
}

static void answer_came(zcl_reads_t *reads, uint8_t tsn)
{
    reads->first = (uint8_t)(tsn + 1);
    reads->open = tsn != reads->last;
}

static void send_read(zcl_reads_t *reads, uint16_t short_addr, uint8_t endpoint, uint16_t cluster, uint16_t attribute)
{
    esp_zb_zcl_read_attr_cmd_t req = {
        .zcl_basic_cmd = {
            .dst_addr_u.addr_short = short_addr,
            .dst_endpoint = endpoint,
            .src_endpoint = ESP_ZB_GATEWAY_ENDPOINT,
        },
        .address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        .clusterID = cluster,
        .attr_number = 1,
        .attr_field = &attribute,
    };
    uint8_t tsn = esp_zb_zcl_read_attr_cmd_req(&req);
    if (!reads->open || (uint8_t)(tsn - reads->first) > MAX_READ_AGE) {
        reads->first = tsn;
    }
    reads->last = tsn;
    reads->open = true;
}

static void read_level(gateway_zigbee_runtime_handle_t handle, on_off_poll_entry_t *entry)
{
    int64_t now = esp_timer_get_time();
    if (entry->level_unanswered >= LEVEL_MAX_UNANSWERED && now - entry->level_asked_at_us < LEVEL_RETRY_US) {
        return;
    }
    entry->level_asked_at_us = now;
    entry->level_pending = true;
    send_read(&entry->level_reads, entry->short_addr, on_off_endpoint(handle, entry->short_addr),
              ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID);
}

static void read_on_off(gateway_zigbee_runtime_handle_t handle, on_off_poll_entry_t *entry)
{
    send_read(&entry->on_off_reads, entry->short_addr, on_off_endpoint(handle, entry->short_addr),
              ESP_ZB_ZCL_CLUSTER_ID_ON_OFF, ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID);
}

/* The brightness goes first: when the On/Off state arrives, it is known whether the lamp has a brightness. */
static void read_state(gateway_zigbee_runtime_handle_t handle, on_off_poll_entry_t *entry)
{
    if (entry->unanswered <= 1) {
        read_level(handle, entry);
    }
    read_on_off(handle, entry);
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
    read_state(handle, entry);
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
    read_state(handle, entry);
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
static bool set_up_reporting(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr, uint8_t endpoint,
                             uint16_t cluster)
{
    bool level = cluster == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL;
    uint8_t level_change = 1;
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
            .cluster_id = cluster,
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
            .attributeID = level ? ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID : ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
            .attrType = level ? ESP_ZB_ZCL_ATTR_TYPE_U8 : ESP_ZB_ZCL_ATTR_TYPE_BOOL,
            .min_interval = level ? LEVEL_REPORT_MIN_INTERVAL_S : 0,
            .max_interval = REPORT_MAX_INTERVAL_S,
            .reportable_change = level ? &level_change : NULL,
        };
        esp_zb_zcl_config_report_cmd_t report = {
            .zcl_basic_cmd = {
                .dst_addr_u.addr_short = short_addr,
                .dst_endpoint = endpoint,
                .src_endpoint = ESP_ZB_GATEWAY_ENDPOINT,
            },
            .address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
            .clusterID = cluster,
            .record_number = 1,
            .record_field = &record,
        };
        esp_zb_zcl_config_report_cmd_req(&report);
        return true;
    }
    return false;
}

static void read_again_cb(uint8_t index)
{
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (!handle || index >= ON_OFF_POLL_ENTRIES || handle->on_off_poll[index].short_addr == 0) {
        return;
    }
    on_off_poll_entry_t *entry = &handle->on_off_poll[index];
    if (entry->level_reads.open && device_service_get_level(handle->device_service, entry->short_addr) !=
                                       GATEWAY_LEVEL_NONE) {
        read_level(handle, entry);
    }
    if (entry->on_off_reads.open) {
        read_on_off(handle, entry);
    }
}

/* A device that may be away is not asked again: each request without an answer takes memory for seconds. */
static void read_again_later(gateway_zigbee_runtime_handle_t handle, const on_off_poll_entry_t *entry)
{
    uint8_t index = (uint8_t)(entry - handle->on_off_poll);
    esp_zb_scheduler_alarm_cancel(read_again_cb, index);
    if (entry->unanswered <= 1) {
        esp_zb_scheduler_alarm(read_again_cb, index, READ_AGAIN_MS);
    }
}

static void read_soon_cb(uint8_t index)
{
    gateway_zigbee_runtime_handle_t handle = gateway_zigbee_runtime_get_active();
    if (handle && index < ON_OFF_POLL_ENTRIES && handle->on_off_poll[index].short_addr != 0) {
        request_state(handle, &handle->on_off_poll[index]);
        read_again_later(handle, &handle->on_off_poll[index]);
    }
}

static void read_in(gateway_zigbee_runtime_handle_t handle, const on_off_poll_entry_t *entry, uint32_t delay_ms)
{
    uint8_t index = (uint8_t)(entry - handle->on_off_poll);
    esp_zb_scheduler_alarm_cancel(read_soon_cb, index);
    esp_zb_scheduler_alarm(read_soon_cb, index, delay_ms);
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
    /* What the device said until now is about its old state. */
    entry->on_off_reads.open = false;
    entry->level_reads.open = false;
    read_in(handle, entry, joined ? READ_AFTER_JOIN_MS : READ_AFTER_COMMAND_MS);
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

/* It has power, but only an answer that counts ends its absence. */
static void device_is_there(on_off_poll_entry_t *entry)
{
    if (entry->unanswered >= MAX_UNANSWERED) {
        entry->unanswered = MAX_UNANSWERED - 1;
    }
}

void on_off_handle_value(gateway_zigbee_runtime_handle_t handle, const esp_zb_zcl_addr_t *src, uint8_t src_endpoint,
                         const esp_zb_zcl_attribute_t *attribute, int read_tsn)
{
    if (src->addr_type != ESP_ZB_ZCL_ADDR_TYPE_SHORT || src_endpoint != on_off_endpoint(handle, src->u.short_addr) ||
        attribute->id != ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID || attribute->data.type != ESP_ZB_ZCL_ATTR_TYPE_BOOL ||
        !attribute->data.value) {
        return;
    }
    uint16_t short_addr = src->u.short_addr;
    gateway_on_off_state_t state = *(const uint8_t *)attribute->data.value ? GATEWAY_ON_OFF_ON : GATEWAY_ON_OFF_OFF;
    gateway_on_off_state_t known = device_service_get_on_off(handle->device_service, short_addr);
    bool changed = known != state;
    on_off_poll_entry_t *entry = find_poll_entry(handle, short_addr);
    if (entry && read_tsn != ZCL_REPORT) {
        if (!answer_is_wanted(&entry->on_off_reads, (uint8_t)read_tsn)) {
            /* Late: the state may have changed since. */
            device_is_there(entry);
            return;
        }
        answer_came(&entry->on_off_reads, (uint8_t)read_tsn);
        entry->answers_reads = true;
    } else if (entry && entry->answers_reads && (changed || entry->on_off_reads.open) &&
               known != GATEWAY_ON_OFF_UNKNOWN) {
        device_is_there(entry);
        entry->on_off_reads.open = false;
        read_on_off(handle, entry);
        read_again_later(handle, entry);
        return;
    }
    if (device_service_set_on_off(handle->device_service, short_addr, state) != GATEWAY_STATUS_OK) {
        return;
    }
    if (changed) {
        ESP_LOGI(TAG, "Device 0x%04x is %s", short_addr, state == GATEWAY_ON_OFF_ON ? "ON" : "OFF");
    }
    entry = poll_entry(handle, short_addr);
    if (!entry) {
        return;
    }
    bool was_away = entry->unanswered > 1;
    entry->endpoint = src_endpoint;
    entry->endpoint_sure = true;
    entry->unanswered = 0;
    entry->responsive = true;
    if (!entry->reporting) {
        /* If it does not work now, the answer to the next poll brings another chance. */
        entry->reporting = set_up_reporting(handle, short_addr, src_endpoint, ESP_ZB_ZCL_CLUSTER_ID_ON_OFF);
    }
    if (entry->level_pending && entry->level_unanswered < LEVEL_MAX_UNANSWERED &&
        ++entry->level_unanswered == LEVEL_MAX_UNANSWERED) {
        (void)device_service_set_level(handle->device_service, short_addr, GATEWAY_LEVEL_NONE);
    }
    entry->level_pending = false;
    if (was_away) {
        read_level(handle, entry);
    }
}

void level_handle_value(gateway_zigbee_runtime_handle_t handle, const esp_zb_zcl_addr_t *src, uint8_t src_endpoint,
                        const esp_zb_zcl_attribute_t *attribute, int read_tsn)
{
    if (src->addr_type != ESP_ZB_ZCL_ADDR_TYPE_SHORT || src_endpoint != on_off_endpoint(handle, src->u.short_addr) ||
        attribute->id != ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID ||
        attribute->data.type != ESP_ZB_ZCL_ATTR_TYPE_U8 || !attribute->data.value) {
        return;
    }
    uint16_t short_addr = src->u.short_addr;
    uint8_t level = *(const uint8_t *)attribute->data.value;
    level = level < 1 ? 1 : level > GATEWAY_LEVEL_MAX ? GATEWAY_LEVEL_MAX : level;
    uint8_t known = device_service_get_level(handle->device_service, short_addr);
    on_off_poll_entry_t *entry = find_poll_entry(handle, short_addr);
    if (read_tsn == ZCL_REPORT) {
        /* It may be a step on the way to the new brightness: some lamps go through the lowest one to switch on. */
        entry = entry ? entry : poll_entry(handle, short_addr);
        if (entry && (known != level || entry->level_reads.open)) {
            entry->level_reads.open = false;
            read_in(handle, entry, READ_AFTER_COMMAND_MS);
        }
        return;
    }
    if (entry) {
        entry->level_pending = false;
        entry->level_unanswered = 0;
        if (answer_is_wanted(&entry->level_reads, (uint8_t)read_tsn)) {
            answer_came(&entry->level_reads, (uint8_t)read_tsn);
        } else if (known != GATEWAY_LEVEL_NONE) {
            return;
        }
    }
    if (device_service_set_level(handle->device_service, short_addr, level) != GATEWAY_STATUS_OK) {
        return;
    }
    if (known != level) {
        ESP_LOGI(TAG, "Device 0x%04x has brightness %u", short_addr, level);
    }
    entry = poll_entry(handle, short_addr);
    if (entry && !entry->level_reporting) {
        entry->level_reporting = set_up_reporting(handle, short_addr, src_endpoint,
                                                  ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL);
    }
}
