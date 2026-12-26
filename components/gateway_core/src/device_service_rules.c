#include "device_service_rules.h"

#include <stdio.h>
#include <string.h>

static const char *device_rules_name_prefix(const char *prefix)
{
    return (prefix && prefix[0] != '\0') ? prefix : "Device";
}

static void device_rules_default_name(char *out, size_t out_size, const char *prefix, uint16_t short_addr)
{
    snprintf(out, out_size, "%s 0x%04x", device_rules_name_prefix(prefix), short_addr);
}

static bool device_rules_has_default_name(const gateway_device_record_t *record, const char *prefix)
{
    char default_name[sizeof(record->name)];
    device_rules_default_name(default_name, sizeof(default_name), prefix, record->short_addr);
    return strcmp(record->name, default_name) == 0;
}

static void device_rules_remove_at(gateway_device_record_t *devices, int *device_count, int idx)
{
    for (int i = idx; i < (*device_count - 1); i++) {
        devices[i] = devices[i + 1];
    }
    (*device_count)--;
}

/* Another device uses this record's address now. Only a name given by the user is worth keeping. */
static void device_rules_release_addr(gateway_device_record_t *devices, int *device_count, int idx, const char *prefix)
{
    if (device_rules_has_default_name(&devices[idx], prefix)) {
        device_rules_remove_at(devices, device_count, idx);
    } else {
        devices[idx].short_addr = GATEWAY_SHORT_ADDR_NONE;
    }
}

/*
 * The IEEE address identifies a device; the short address is only its current network address and may
 * change on rejoin. Afterwards no other record has this IEEE or this short address.
 */
device_service_rules_result_t device_service_rules_upsert(
    gateway_device_record_t *devices,
    int *device_count,
    size_t max_devices,
    uint16_t short_addr,
    const gateway_ieee_addr_t ieee_addr,
    const char *default_name_prefix)
{
    if (!devices || !device_count || !ieee_addr || *device_count < 0 || short_addr == GATEWAY_SHORT_ADDR_NONE) {
        return DEVICE_SERVICE_RULES_RESULT_INVALID_ARG;
    }

    /* Keep the oldest record; later duplicates saved by earlier firmware are merged into it below. */
    int idx = -1;
    for (int i = 0; i < *device_count; i++) {
        if (memcmp(devices[i].ieee_addr, ieee_addr, sizeof(devices[i].ieee_addr)) == 0) {
            idx = i;
            break;
        }
    }

    bool changed = false;
    if (idx >= 0) {
        gateway_device_record_t *record = &devices[idx];
        if (record->short_addr != short_addr) {
            if (device_rules_has_default_name(record, default_name_prefix)) {
                device_rules_default_name(record->name, sizeof(record->name), default_name_prefix, short_addr);
            }
            record->short_addr = short_addr;
            changed = true;
        }
        bool name_adopted = false;
        for (int i = *device_count - 1; i > idx; i--) {
            bool same_device = memcmp(devices[i].ieee_addr, ieee_addr, sizeof(devices[i].ieee_addr)) == 0;
            if (same_device && !name_adopted && !device_rules_has_default_name(&devices[i], default_name_prefix)) {
                /* The newest duplicate was the working one, so its user-given name is the current one. */
                memcpy(devices[idx].name, devices[i].name, sizeof(devices[idx].name));
                name_adopted = true;
            }
            if (same_device) {
                device_rules_remove_at(devices, device_count, i);
                changed = true;
            }
        }
    }

    for (int i = *device_count - 1; i >= 0; i--) {
        if (devices[i].short_addr == short_addr && memcmp(devices[i].ieee_addr, ieee_addr, sizeof(devices[i].ieee_addr)) != 0) {
            device_rules_release_addr(devices, device_count, i, default_name_prefix);
            changed = true;
        }
    }
    if (idx >= 0) {
        return changed ? DEVICE_SERVICE_RULES_RESULT_UPDATED : DEVICE_SERVICE_RULES_RESULT_NO_CHANGE;
    }

    if ((size_t)(*device_count) >= max_devices) {
        /* A device in the network matters more than the name of one that is not. */
        int spare = 0;
        while (spare < *device_count && devices[spare].short_addr != GATEWAY_SHORT_ADDR_NONE) {
            spare++;
        }
        if (spare == *device_count) {
            return DEVICE_SERVICE_RULES_RESULT_LIMIT_REACHED;
        }
        device_rules_remove_at(devices, device_count, spare);
    }

    gateway_device_record_t *slot = &devices[*device_count];
    slot->short_addr = short_addr;
    memcpy(slot->ieee_addr, ieee_addr, sizeof(slot->ieee_addr));
    device_rules_default_name(slot->name, sizeof(slot->name), default_name_prefix, short_addr);
    (*device_count)++;
    return DEVICE_SERVICE_RULES_RESULT_ADDED;
}

bool device_service_rules_merge_duplicates(
    gateway_device_record_t *devices,
    int *device_count,
    const char *default_name_prefix)
{
    if (!devices || !device_count) {
        return false;
    }

    /* From the newest record: its address is most likely the current one. Start over when records have moved. */
    bool changed = false;
    int i = *device_count - 1;
    while (i >= 0) {
        gateway_device_record_t record = devices[i];
        if (device_service_rules_upsert(devices, device_count, (size_t)*device_count, record.short_addr, record.ieee_addr,
                                        default_name_prefix) == DEVICE_SERVICE_RULES_RESULT_UPDATED) {
            changed = true;
            i = *device_count;
        }
        i--;
    }
    return changed;
}

bool device_service_rules_rename(
    gateway_device_record_t *devices,
    int device_count,
    uint16_t short_addr,
    const char *new_name)
{
    int idx = device_service_rules_find_index_by_short_addr(devices, device_count, short_addr);
    if (idx < 0 || !new_name || strcmp(devices[idx].name, new_name) == 0) {
        return false;
    }
    strncpy(devices[idx].name, new_name, sizeof(devices[idx].name) - 1);
    devices[idx].name[sizeof(devices[idx].name) - 1] = '\0';
    return true;
}

int device_service_rules_find_index_by_short_addr(
    const gateway_device_record_t *devices,
    int device_count,
    uint16_t short_addr)
{
    if (!devices || device_count <= 0 || short_addr == GATEWAY_SHORT_ADDR_NONE) {
        return -1;
    }

    for (int i = 0; i < device_count; i++) {
        if (devices[i].short_addr == short_addr) {
            return i;
        }
    }

    return -1;
}

bool device_service_rules_delete_by_short_addr(
    gateway_device_record_t *devices,
    int *device_count,
    uint16_t short_addr,
    gateway_device_record_t *deleted_record)
{
    if (!devices || !device_count || *device_count <= 0) {
        return false;
    }

    int found_idx = device_service_rules_find_index_by_short_addr(devices, *device_count, short_addr);
    if (found_idx < 0) {
        return false;
    }

    if (deleted_record) {
        *deleted_record = devices[found_idx];
    }

    device_rules_remove_at(devices, device_count, found_idx);
    return true;
}
