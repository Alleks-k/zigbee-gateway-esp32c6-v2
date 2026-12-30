#pragma once

#include <stddef.h>
#include <stdint.h>

#include "device_service_lock_port.h"
#include "device_service_repo_port.h"
#include "gateway_runtime_types.h"
#include "gateway_status.h"

typedef struct device_service device_service_t;
typedef device_service_t *device_service_handle_t;

typedef void (*device_service_on_list_changed_fn)(void *ctx);
typedef void (*device_service_on_delete_request_fn)(void *ctx, uint16_t short_addr, const gateway_ieee_addr_t ieee_addr);

typedef struct {
    device_service_on_list_changed_fn on_list_changed;
    device_service_on_delete_request_fn on_delete_request;
    void *ctx;
} device_service_notifier_t;

typedef struct {
    const device_service_lock_port_t *lock_port;
    const device_service_repo_port_t *repo_port;
    const device_service_notifier_t *notifier;
} device_service_init_params_t;

gateway_status_t device_service_create_with_params(const device_service_init_params_t *params,
                                                   device_service_handle_t *out_handle);
gateway_status_t device_service_create(device_service_handle_t *out_handle);
void device_service_destroy(device_service_handle_t handle);
gateway_status_t device_service_init(device_service_handle_t handle);
gateway_status_t device_service_set_notifier(device_service_handle_t handle, const device_service_notifier_t *notifier);
gateway_status_t device_service_add_with_ieee(device_service_handle_t handle, uint16_t addr, gateway_ieee_addr_t ieee);
gateway_status_t device_service_update_name(device_service_handle_t handle, uint16_t addr, const char *new_name);
gateway_status_t device_service_delete(device_service_handle_t handle, uint16_t addr);
/* Last On/Off state reported by the device. Listeners are notified only when it changes. */
gateway_status_t device_service_set_on_off(device_service_handle_t handle, uint16_t addr, gateway_on_off_state_t state);
gateway_on_off_state_t device_service_get_on_off(device_service_handle_t handle, uint16_t addr);
/*
 * Last brightness reported by the device, GATEWAY_LEVEL_NONE if it has none. It stays when the device stops answering,
 * because it also says that the device is a lamp with brightness.
 */
gateway_status_t device_service_set_level(device_service_handle_t handle, uint16_t addr, uint8_t level);
uint8_t device_service_get_level(device_service_handle_t handle, uint16_t addr);
/* Devices with a current network address. */
int device_service_get_snapshot(device_service_handle_t handle, zb_device_t *out, size_t max_items);
/*
 * Every saved device, its On/Off state and brightness. Without a network address (GATEWAY_SHORT_ADDR_NONE) the state is
 * unknown.
 */
int device_service_get_saved(device_service_handle_t handle, zb_device_t *out, gateway_on_off_state_t *out_states,
                             uint8_t *out_levels, size_t max_items);
