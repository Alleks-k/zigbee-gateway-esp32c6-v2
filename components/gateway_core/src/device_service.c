#include "device_service_internal.h"

#include <stdlib.h>
#include <string.h>

#include "device_service_rules.h"

static gateway_status_t device_service_lock_ensure(device_service_handle_t handle)
{
    if (!handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    if (!handle->lock_port || !handle->lock_port->create) {
        return GATEWAY_STATUS_INVALID_STATE;
    }
    if (handle->lock_handle) {
        return GATEWAY_STATUS_OK;
    }
    return handle->lock_port->create(handle->lock_port->ctx, &handle->lock_handle);
}

static void device_service_lock_destroy(device_service_handle_t handle)
{
    if (!handle || !handle->lock_handle || !handle->lock_port || !handle->lock_port->destroy) {
        return;
    }
    handle->lock_port->destroy(handle->lock_port->ctx, handle->lock_handle);
    handle->lock_handle = NULL;
}

static void device_service_lock_acquire(device_service_handle_t handle)
{
    if (!handle || !handle->lock_handle || !handle->lock_port || !handle->lock_port->enter) {
        return;
    }
    handle->lock_port->enter(handle->lock_port->ctx, handle->lock_handle);
}

static void device_service_lock_release(device_service_handle_t handle)
{
    if (!handle || !handle->lock_handle || !handle->lock_port || !handle->lock_port->exit) {
        return;
    }
    handle->lock_port->exit(handle->lock_port->ctx, handle->lock_handle);
}

static void device_service_notify_list_changed(device_service_handle_t handle)
{
    if (!handle || !handle->on_list_changed) {
        return;
    }
    handle->on_list_changed(handle->notifier_ctx);
}

static void device_service_notify_delete_request(device_service_handle_t handle, uint16_t short_addr, gateway_ieee_addr_t ieee_addr)
{
    if (!handle || !handle->on_delete_request) {
        return;
    }
    handle->on_delete_request(handle->notifier_ctx, short_addr, ieee_addr);
}

static bool on_off_entry_used(const device_on_off_entry_t *entry)
{
    return entry->state != GATEWAY_ON_OFF_UNKNOWN || entry->level != GATEWAY_LEVEL_NONE;
}

static device_on_off_entry_t *find_on_off_locked(device_service_handle_t handle, const gateway_ieee_addr_t ieee)
{
    for (int i = 0; i < MAX_DEVICES; i++) {
        device_on_off_entry_t *entry = &handle->on_off[i];
        if (on_off_entry_used(entry) && memcmp(entry->ieee_addr, ieee, sizeof(entry->ieee_addr)) == 0) {
            return entry;
        }
    }
    return NULL;
}

/* A free entry, or one whose device is no longer in the list. There are as many entries as devices. */
static device_on_off_entry_t *claim_on_off_locked(device_service_handle_t handle)
{
    for (int i = 0; i < MAX_DEVICES; i++) {
        device_on_off_entry_t *entry = &handle->on_off[i];
        bool in_list = false;
        for (int j = 0; j < handle->device_count && on_off_entry_used(entry); j++) {
            in_list |= memcmp(entry->ieee_addr, handle->devices[j].ieee_addr, sizeof(entry->ieee_addr)) == 0;
        }
        if (!in_list) {
            return entry;
        }
    }
    return NULL;
}

gateway_status_t device_service_create_with_params(const device_service_init_params_t *params,
                                                   device_service_handle_t *out_handle)
{
    if (!out_handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    device_service_handle_t handle = calloc(1, sizeof(*handle));
    if (!handle) {
        return GATEWAY_STATUS_NO_MEM;
    }

    if (params) {
        handle->lock_port = params->lock_port;
        handle->repo_port = params->repo_port;
        if (params->notifier) {
            handle->on_list_changed = params->notifier->on_list_changed;
            handle->on_delete_request = params->notifier->on_delete_request;
            handle->notifier_ctx = params->notifier->ctx;
        }
    }

    *out_handle = handle;
    return GATEWAY_STATUS_OK;
}

gateway_status_t device_service_create(device_service_handle_t *out_handle)
{
    return device_service_create_with_params(NULL, out_handle);
}

void device_service_destroy(device_service_handle_t handle)
{
    if (!handle) {
        return;
    }

    device_service_lock_destroy(handle);
    handle->device_count = 0;
    memset(handle->devices, 0, sizeof(handle->devices));
    free(handle);
}

gateway_status_t device_service_init(device_service_handle_t handle)
{
    if (!handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    if (!handle->lock_port || !handle->repo_port) {
        return GATEWAY_STATUS_INVALID_STATE;
    }

    gateway_status_t lock_ret = device_service_lock_ensure(handle);
    if (lock_ret != GATEWAY_STATUS_OK) {
        return lock_ret;
    }
    device_service_lock_acquire(handle);
    gateway_status_t load_ret = device_service_storage_load_locked(handle);
    device_service_lock_release(handle);

    return load_ret;
}

gateway_status_t device_service_set_notifier(device_service_handle_t handle, const device_service_notifier_t *notifier)
{
    if (!handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    if (!notifier) {
        handle->on_list_changed = NULL;
        handle->on_delete_request = NULL;
        handle->notifier_ctx = NULL;
        return GATEWAY_STATUS_OK;
    }

    handle->on_list_changed = notifier->on_list_changed;
    handle->on_delete_request = notifier->on_delete_request;
    handle->notifier_ctx = notifier->ctx;
    return GATEWAY_STATUS_OK;
}

static void device_service_restore_snapshot(device_service_handle_t handle, const zb_device_t *snapshot, int snapshot_count)
{
    if (!handle || !snapshot || snapshot_count < 0 || snapshot_count > MAX_DEVICES) {
        return;
    }

    memcpy(handle->devices, snapshot, sizeof(zb_device_t) * MAX_DEVICES);
    handle->device_count = snapshot_count;
}

gateway_status_t device_service_add_with_ieee(device_service_handle_t handle, uint16_t addr, gateway_ieee_addr_t ieee)
{
    if (!handle || !ieee) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    gateway_status_t lock_ret = device_service_lock_ensure(handle);
    if (lock_ret != GATEWAY_STATUS_OK) {
        return lock_ret;
    }

    zb_device_t snapshot[MAX_DEVICES] = {0};
    int snapshot_count = 0;
    bool changed = false;
    gateway_status_t ret = GATEWAY_STATUS_OK;

    device_service_lock_acquire(handle);

    snapshot_count = handle->device_count;
    memcpy(snapshot, handle->devices, sizeof(snapshot));

    device_service_rules_result_t upsert_result = device_service_rules_upsert(
        handle->devices, &handle->device_count, MAX_DEVICES, addr, ieee, DEVICE_SERVICE_DEFAULT_NAME_PREFIX);
    switch (upsert_result) {
    case DEVICE_SERVICE_RULES_RESULT_ADDED:
    case DEVICE_SERVICE_RULES_RESULT_UPDATED:
        changed = true;
        ret = device_service_storage_save_locked(handle);
        if (ret != GATEWAY_STATUS_OK) {
            device_service_restore_snapshot(handle, snapshot, snapshot_count);
            changed = false;
        }
        break;
    case DEVICE_SERVICE_RULES_RESULT_NO_CHANGE:
        ret = GATEWAY_STATUS_OK;
        break;
    case DEVICE_SERVICE_RULES_RESULT_LIMIT_REACHED:
        ret = GATEWAY_STATUS_NO_MEM;
        break;
    case DEVICE_SERVICE_RULES_RESULT_INVALID_ARG:
    default:
        ret = GATEWAY_STATUS_INVALID_ARG;
        break;
    }

    device_service_lock_release(handle);

    if (ret == GATEWAY_STATUS_OK && changed) {
        device_service_notify_list_changed(handle);
    }
    return ret;
}

gateway_status_t device_service_update_name(device_service_handle_t handle, uint16_t addr, const char *new_name)
{
    if (!handle || !new_name) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    gateway_status_t lock_ret = device_service_lock_ensure(handle);
    if (lock_ret != GATEWAY_STATUS_OK) {
        return lock_ret;
    }

    zb_device_t snapshot[MAX_DEVICES] = {0};
    int snapshot_count = 0;
    gateway_status_t ret = GATEWAY_STATUS_OK;

    device_service_lock_acquire(handle);

    int idx = device_service_rules_find_index_by_short_addr(handle->devices, handle->device_count, addr);
    if (idx < 0) {
        device_service_lock_release(handle);
        return GATEWAY_STATUS_NOT_FOUND;
    }
    if (strcmp(handle->devices[idx].name, new_name) == 0) {
        device_service_lock_release(handle);
        return GATEWAY_STATUS_OK;
    }

    snapshot_count = handle->device_count;
    memcpy(snapshot, handle->devices, sizeof(snapshot));

    bool renamed = device_service_rules_rename(handle->devices, handle->device_count, addr, new_name);
    if (renamed) {
        ret = device_service_storage_save_locked(handle);
        if (ret != GATEWAY_STATUS_OK) {
            device_service_restore_snapshot(handle, snapshot, snapshot_count);
        }
    } else {
        ret = GATEWAY_STATUS_FAIL;
    }

    device_service_lock_release(handle);

    if (ret == GATEWAY_STATUS_OK && renamed) {
        device_service_notify_list_changed(handle);
    }
    return ret;
}

gateway_status_t device_service_delete(device_service_handle_t handle, uint16_t addr)
{
    if (!handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }

    gateway_status_t lock_ret = device_service_lock_ensure(handle);
    if (lock_ret != GATEWAY_STATUS_OK) {
        return lock_ret;
    }

    zb_device_t snapshot[MAX_DEVICES] = {0};
    int snapshot_count = 0;
    gateway_status_t ret = GATEWAY_STATUS_OK;
    gateway_device_record_t deleted_device = {0};
    bool deleted = false;

    device_service_lock_acquire(handle);

    int idx = device_service_rules_find_index_by_short_addr(handle->devices, handle->device_count, addr);
    if (idx < 0) {
        device_service_lock_release(handle);
        return GATEWAY_STATUS_NOT_FOUND;
    }

    snapshot_count = handle->device_count;
    memcpy(snapshot, handle->devices, sizeof(snapshot));
    deleted_device = handle->devices[idx];

    deleted = device_service_rules_delete_by_short_addr(handle->devices, &handle->device_count, addr, &deleted_device);
    if (deleted) {
        ret = device_service_storage_save_locked(handle);
        if (ret != GATEWAY_STATUS_OK) {
            device_service_restore_snapshot(handle, snapshot, snapshot_count);
            deleted = false;
        } else {
            device_on_off_entry_t *entry = find_on_off_locked(handle, deleted_device.ieee_addr);
            if (entry) {
                *entry = (device_on_off_entry_t){0};
            }
        }
    } else {
        ret = GATEWAY_STATUS_FAIL;
    }

    device_service_lock_release(handle);

    if (ret == GATEWAY_STATUS_OK && deleted) {
        device_service_notify_delete_request(handle, deleted_device.short_addr, deleted_device.ieee_addr);
        device_service_notify_list_changed(handle);
    }
    return ret;
}

/* The entry of a listed device; a new one if there is none and create is set. */
static device_on_off_entry_t *on_off_entry_locked(device_service_handle_t handle, int device_index, bool create)
{
    const uint8_t *ieee = handle->devices[device_index].ieee_addr;
    device_on_off_entry_t *entry = find_on_off_locked(handle, ieee);
    if (!entry && create) {
        entry = claim_on_off_locked(handle);
        if (entry) {
            *entry = (device_on_off_entry_t){0};
            memcpy(entry->ieee_addr, ieee, sizeof(entry->ieee_addr));
        }
    }
    return entry;
}

gateway_status_t device_service_set_on_off(device_service_handle_t handle, uint16_t addr, gateway_on_off_state_t state)
{
    if (!handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    gateway_status_t ret = device_service_lock_ensure(handle);
    if (ret != GATEWAY_STATUS_OK) {
        return ret;
    }

    bool changed = false;
    device_service_lock_acquire(handle);
    int idx = device_service_rules_find_index_by_short_addr(handle->devices, handle->device_count, addr);
    if (idx < 0) {
        ret = GATEWAY_STATUS_NOT_FOUND;
    } else {
        device_on_off_entry_t *entry = on_off_entry_locked(handle, idx, state != GATEWAY_ON_OFF_UNKNOWN);
        if (entry && entry->state != state) {
            entry->state = state;
            changed = true;
        }
    }
    device_service_lock_release(handle);

    if (changed) {
        device_service_notify_list_changed(handle);
    }
    return ret;
}

gateway_status_t device_service_set_level(device_service_handle_t handle, uint16_t addr, uint8_t level)
{
    if (!handle) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    gateway_status_t ret = device_service_lock_ensure(handle);
    if (ret != GATEWAY_STATUS_OK) {
        return ret;
    }

    bool changed = false;
    device_service_lock_acquire(handle);
    int idx = device_service_rules_find_index_by_short_addr(handle->devices, handle->device_count, addr);
    if (idx < 0) {
        ret = GATEWAY_STATUS_NOT_FOUND;
    } else {
        device_on_off_entry_t *entry = on_off_entry_locked(handle, idx, level != GATEWAY_LEVEL_NONE);
        if (entry && entry->level != level) {
            entry->level = level;
            changed = true;
        }
    }
    device_service_lock_release(handle);

    if (changed) {
        device_service_notify_list_changed(handle);
    }
    return ret;
}

static device_on_off_entry_t get_entry(device_service_handle_t handle, uint16_t addr)
{
    device_on_off_entry_t out = {0};
    if (!handle) {
        return out;
    }
    device_service_lock_acquire(handle);
    int idx = device_service_rules_find_index_by_short_addr(handle->devices, handle->device_count, addr);
    const device_on_off_entry_t *entry = idx >= 0 ? find_on_off_locked(handle, handle->devices[idx].ieee_addr) : NULL;
    if (entry) {
        out = *entry;
    }
    device_service_lock_release(handle);
    return out;
}

gateway_on_off_state_t device_service_get_on_off(device_service_handle_t handle, uint16_t addr)
{
    return get_entry(handle, addr).state;
}

uint8_t device_service_get_level(device_service_handle_t handle, uint16_t addr)
{
    return get_entry(handle, addr).level;
}

int device_service_get_snapshot(device_service_handle_t handle, zb_device_t *out, size_t max_items)
{
    if (!handle || !out || max_items == 0) {
        return 0;
    }

    device_service_lock_acquire(handle);

    int count = 0;
    for (int i = 0; i < handle->device_count && (size_t)count < max_items; i++) {
        if (handle->devices[i].short_addr != GATEWAY_SHORT_ADDR_NONE) {
            out[count++] = handle->devices[i];
        }
    }

    device_service_lock_release(handle);
    return count;
}

int device_service_get_saved(device_service_handle_t handle, zb_device_t *out, gateway_on_off_state_t *out_states,
                             uint8_t *out_levels, size_t max_items)
{
    if (!handle || !out || !out_states || !out_levels) {
        return 0;
    }

    device_service_lock_acquire(handle);

    int count = 0;
    for (; count < handle->device_count && (size_t)count < max_items; count++) {
        const device_on_off_entry_t *entry = find_on_off_locked(handle, handle->devices[count].ieee_addr);
        /* Without an address the device is not polled, so its last state is not current. */
        bool current = entry && handle->devices[count].short_addr != GATEWAY_SHORT_ADDR_NONE;
        out[count] = handle->devices[count];
        out_states[count] = current ? entry->state : GATEWAY_ON_OFF_UNKNOWN;
        out_levels[count] = entry ? entry->level : GATEWAY_LEVEL_NONE;
    }

    device_service_lock_release(handle);
    return count;
}
