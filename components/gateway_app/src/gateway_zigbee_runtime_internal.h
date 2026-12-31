#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "device_service.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_zigbee_core.h"
#include "gateway_zigbee_runtime.h"
#include "state_store.h"
#include "zigbee_service.h"

/* Twice the device list: a device that joins is handled here before the list has its new address. */
#define ON_OFF_POLL_ENTRIES (2 * MAX_DEVICES)

/*
 * Questions for the endpoint and requests to bind. The stack has room for 16 unanswered requests to devices; a few
 * places stay free for other requests.
 */
#define MAX_OPEN_QUESTIONS 12

/*
 * The reads of one value whose answers are still wanted. An answer can come seconds late, when the radio lost it at
 * first. If the value may have changed in the meantime, only answers to later reads count.
 */
typedef struct {
    uint8_t first; /* transaction numbers of the oldest and the latest read */
    uint8_t last;
    bool open; /* false: no answer is wanted, because it came or because the value may have changed */
} zcl_reads_t;

typedef struct {
    uint16_t short_addr; /* 0 is the coordinator, so it marks a free entry */
    uint8_t endpoint;    /* the one with the On/Off server, 0 if not known */
    bool endpoint_sure;  /* false: ask the device, meanwhile use the endpoint above */
    int64_t asked_at_us; /* when the endpoint was last asked for */
    uint8_t questions;   /* how often it was asked for */
    bool responsive;     /* answered an On/Off read since it was last seen joining */
    bool reporting;      /* was asked to report changes since then */
    uint8_t unanswered;
    bool level_reporting;     /* the same as above for the brightness */
    bool level_pending;       /* asked for the brightness, neither it nor an On/Off state has come since */
    uint8_t level_unanswered; /* how often in a row the On/Off state came instead */
    int64_t level_asked_at_us;
    zcl_reads_t on_off_reads;
    zcl_reads_t level_reads;
    bool answers_reads; /* so a report need not be trusted: it can be late too */
} on_off_poll_entry_t;

struct gateway_zigbee_runtime {
    esp_event_handler_instance_t delete_req_handler;
    int64_t last_live_lqi_refresh_us;
    device_service_handle_t device_service;
    gateway_state_handle_t gateway_state;
    zigbee_service_handle_t zigbee_service;
    on_off_poll_entry_t on_off_poll[ON_OFF_POLL_ENTRIES];
    uint32_t on_off_poll_tick;
    int64_t question_until_us[MAX_OPEN_QUESTIONS]; /* the stack may keep the question until then; past: free */
    bool on_off_poll_running;
    atomic_bool network_open; /* new devices may join */
    _Atomic uint32_t joined_count;
    atomic_bool network_up; /* restored or formed; the stack alone being started is not enough */
};

gateway_zigbee_runtime_handle_t gateway_zigbee_runtime_get_active(void);
void gateway_zigbee_runtime_set_active(gateway_zigbee_runtime_handle_t handle);

/* Take the Zigbee SDK lock from outside Zigbee callbacks; release with esp_zb_lock_release(). */
esp_err_t gateway_zigbee_runtime_lock(gateway_zigbee_runtime_handle_t handle);
void refresh_lqi_from_live_event(gateway_zigbee_runtime_handle_t handle, const char *reason);
/* Call these with the Zigbee SDK lock held or from Zigbee callbacks. */
void on_off_poll_start(gateway_zigbee_runtime_handle_t handle);
/* Read the state shortly, for example after a command. A device that just joined is set up from scratch. */
void on_off_read_soon(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr, bool joined);
/* The endpoint to send On/Off commands to. */
uint8_t on_off_endpoint(gateway_zigbee_runtime_handle_t handle, uint16_t short_addr);
/* In place of the transaction number of a read: the device sent the value on its own. */
#define ZCL_REPORT (-1)
void on_off_handle_value(gateway_zigbee_runtime_handle_t handle, const esp_zb_zcl_addr_t *src, uint8_t src_endpoint,
                         const esp_zb_zcl_attribute_t *attribute, int read_tsn);
void level_handle_value(gateway_zigbee_runtime_handle_t handle, const esp_zb_zcl_addr_t *src, uint8_t src_endpoint,
                        const esp_zb_zcl_attribute_t *attribute, int read_tsn);
/* Share the radio so that devices find the network for this time. 0 means the network is closed. */
void join_radio_network_open(uint8_t seconds);
/* Give Zigbee priority over Wi-Fi while a joining device exchanges its key. */
void join_radio_exchange_started(uint16_t short_addr);
void join_radio_exchange_ended(uint16_t short_addr);
void gateway_state_publish(gateway_zigbee_runtime_handle_t handle, bool zigbee_started, bool factory_new);
void device_delete_request_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data);
esp_err_t gateway_zigbee_runtime_action_handler(esp_zb_core_action_callback_id_t callback_id, const void *message);
const zigbee_service_runtime_ops_t *gateway_zigbee_runtime_get_ops(void);
