#include "firmware_update.h"

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "FIRMWARE_UPDATE";

#define APP_DESC_OFFSET (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t))

_Static_assert(APP_DESC_OFFSET + sizeof(esp_app_desc_t) == FIRMWARE_UPDATE_HEAD_LEN, "firmware header layout changed");

struct firmware_update {
    const esp_partition_t *slot;
    esp_ota_handle_t ota;
    atomic_size_t expected; /* 0: no upload */
    size_t received;
    atomic_bool installed;
    bool returned;
    char returned_from_version[GATEWAY_FIRMWARE_VERSION_LEN];
};

static void describe_version(const esp_app_desc_t *desc, char out[GATEWAY_FIRMWARE_VERSION_LEN])
{
    const uint8_t *sha = desc->app_elf_sha256;
    snprintf(out, GATEWAY_FIRMWARE_VERSION_LEN, "%.32s (%02x%02x%02x%02x)", desc->version, sha[0], sha[1], sha[2], sha[3]);
}

static bool running_on_trial(void)
{
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

firmware_update_handle_t firmware_update_create(void)
{
    firmware_update_handle_t handle = calloc(1, sizeof(*handle));
    if (!handle) {
        return NULL;
    }
    /* Asked once: this reads the whole other slot to verify it. */
    const esp_partition_t *rejected = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    if (rejected && esp_ota_get_partition_description(rejected, &desc) == ESP_OK) {
        handle->returned = true;
        describe_version(&desc, handle->returned_from_version);
        ESP_LOGW(TAG, "Firmware %s did not work, the previous one is back", handle->returned_from_version);
    }
    return handle;
}

void firmware_update_destroy(firmware_update_handle_t handle)
{
    if (handle) {
        firmware_update_abort(handle);
        free(handle);
    }
}

void firmware_update_get_info(firmware_update_handle_t handle, gateway_firmware_info_t *out)
{
    memset(out, 0, sizeof(*out));
    describe_version(esp_app_get_description(), out->version);
    out->on_trial = running_on_trial();
    out->returned = handle->returned;
    memcpy(out->returned_from_version, handle->returned_from_version, sizeof(out->returned_from_version));
}

gateway_firmware_result_t firmware_update_begin(firmware_update_handle_t handle, size_t size)
{
    firmware_update_abort(handle);
    if (handle->installed) {
        return GATEWAY_FIRMWARE_RESTARTING;
    }
    if (running_on_trial()) {
        return GATEWAY_FIRMWARE_ON_TRIAL;
    }
    handle->slot = esp_ota_get_next_update_partition(NULL);
    if (!handle->slot) {
        ESP_LOGE(TAG, "No slot for a new firmware: the partition table is from an older version");
        return GATEWAY_FIRMWARE_FAILED;
    }
    if (size > handle->slot->size) {
        return GATEWAY_FIRMWARE_TOO_LARGE;
    }
    if (size < FIRMWARE_UPDATE_HEAD_LEN) {
        return GATEWAY_FIRMWARE_WRONG_IMAGE;
    }
    handle->expected = size;
    return GATEWAY_FIRMWARE_OK;
}

static bool image_is_for_this_gateway(const uint8_t *data, size_t len)
{
    if (len < FIRMWARE_UPDATE_HEAD_LEN) {
        return false;
    }
    esp_image_header_t header;
    esp_app_desc_t desc;
    memcpy(&header, data, sizeof(header));
    memcpy(&desc, data + APP_DESC_OFFSET, sizeof(desc));
    return header.magic == ESP_IMAGE_HEADER_MAGIC && header.chip_id == CONFIG_IDF_FIRMWARE_CHIP_ID &&
           desc.magic_word == ESP_APP_DESC_MAGIC_WORD &&
           strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)) == 0;
}

gateway_firmware_result_t firmware_update_write(firmware_update_handle_t handle, const uint8_t *data, size_t len)
{
    if (handle->expected == 0 || len > handle->expected - handle->received) {
        firmware_update_abort(handle);
        return GATEWAY_FIRMWARE_FAILED;
    }
    if (handle->received == 0) {
        /* Checked before anything is erased. */
        if (!image_is_for_this_gateway(data, len)) {
            handle->expected = 0;
            return GATEWAY_FIRMWARE_WRONG_IMAGE;
        }
        /* Erasing as it goes keeps the radio working; the whole slot at once would block it for seconds. */
        esp_err_t err = esp_ota_begin(handle->slot, OTA_WITH_SEQUENTIAL_WRITES, &handle->ota);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to start: %s", esp_err_to_name(err));
            handle->expected = 0;
            return GATEWAY_FIRMWARE_FAILED;
        }
        handle->returned = false;
        handle->returned_from_version[0] = '\0';
    }
    /* Counted first, so that abort knows a write was started. */
    handle->received += len;
    esp_err_t err = esp_ota_write(handle->ota, data, len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to write: %s", esp_err_to_name(err));
        firmware_update_abort(handle);
        return GATEWAY_FIRMWARE_FAILED;
    }
    return GATEWAY_FIRMWARE_OK;
}

static gateway_firmware_result_t install(firmware_update_handle_t handle)
{
    /* Checks the SHA-256 that the build stores in the file, and frees the OTA handle either way. */
    esp_err_t err = esp_ota_end(handle->ota);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "New firmware is damaged: %s", esp_err_to_name(err));
        return err == ESP_ERR_OTA_VALIDATE_FAILED ? GATEWAY_FIRMWARE_DAMAGED : GATEWAY_FIRMWARE_FAILED;
    }
    err = esp_ota_set_boot_partition(handle->slot);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to select the new firmware: %s", esp_err_to_name(err));
        return GATEWAY_FIRMWARE_FAILED;
    }
    handle->installed = true;
    ESP_LOGI(TAG, "New firmware is ready in %s", handle->slot->label);
    return GATEWAY_FIRMWARE_OK;
}

gateway_firmware_result_t firmware_update_finish(firmware_update_handle_t handle)
{
    if (handle->expected == 0 || handle->received != handle->expected) {
        firmware_update_abort(handle);
        return GATEWAY_FIRMWARE_DAMAGED;
    }
    gateway_firmware_result_t result = install(handle);
    handle->received = 0;
    /* Last, so that the update stays in progress until it is over. */
    handle->expected = 0;
    return result;
}

bool firmware_update_in_progress(firmware_update_handle_t handle)
{
    return handle->expected != 0 || handle->installed;
}

void firmware_update_abort(firmware_update_handle_t handle)
{
    if (handle->expected != 0 && handle->received != 0) {
        (void)esp_ota_abort(handle->ota);
    }
    handle->expected = 0;
    handle->received = 0;
}
