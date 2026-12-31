#pragma once

#include "device_service.h"

#include "gateway_status.h"

#define DEVICE_SERVICE_DEFAULT_NAME_PREFIX "Пристрій"

/* Kept in RAM only and matched by IEEE address, so it survives a short address change. */
typedef struct {
    gateway_ieee_addr_t ieee_addr;
    gateway_on_off_state_t state;
    uint8_t level; /* an entry with neither a state nor a level is free */
} device_on_off_entry_t;

struct device_service {
    void *lock_handle;
    const device_service_lock_port_t *lock_port;
    const device_service_repo_port_t *repo_port;
    zb_device_t devices[MAX_DEVICES];
    int device_count;
    device_on_off_entry_t on_off[MAX_DEVICES];
    device_service_on_list_changed_fn on_list_changed;
    device_service_on_delete_request_fn on_delete_request;
    void *notifier_ctx;
};

gateway_status_t device_service_storage_save_locked(device_service_handle_t handle);
gateway_status_t device_service_storage_load_locked(device_service_handle_t handle);
