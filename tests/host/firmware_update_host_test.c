/* Only a complete image of this gateway may become the next firmware; everything else leaves the slots alone. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "firmware_update.h"

#define SLOT_SIZE 20000
#define PART 4096

static const esp_partition_t s_running = {.size = SLOT_SIZE, .label = "ota_0"};
static const esp_partition_t s_other = {.size = SLOT_SIZE, .label = "ota_1"};
static const esp_app_desc_t s_app = {
    .magic_word = ESP_APP_DESC_MAGIC_WORD, .version = "v1", .project_name = "gateway", .app_elf_sha256 = {0x0a, 0xbc, 0xde, 0xf0, 0x11}};

static uint8_t s_flash[SLOT_SIZE];
static size_t s_written;
static int s_open, s_begins, s_boot_changes;
static bool s_on_trial, s_has_rejected, s_has_slot;
static esp_err_t s_begin_result, s_write_result, s_end_result, s_boot_result;

const esp_app_desc_t *esp_app_get_description(void) { return &s_app; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &s_running; }
const esp_partition_t *esp_ota_get_last_invalid_partition(void) { return s_has_rejected ? &s_other : NULL; }

const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start_from)
{
    assert(!start_from);
    return s_has_slot ? &s_other : NULL;
}

esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition, esp_app_desc_t *out)
{
    assert(partition == &s_other);
    *out = s_app;
    memset(out->version, 'x', sizeof(out->version)); /* the longest possible, without a terminator */
    return ESP_OK;
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition, esp_ota_img_states_t *out)
{
    assert(partition == &s_running);
    *out = s_on_trial ? ESP_OTA_IMG_PENDING_VERIFY : ESP_OTA_IMG_VALID;
    return ESP_OK;
}

esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t image_size, esp_ota_handle_t *out_handle)
{
    assert(partition == &s_other && image_size == OTA_WITH_SEQUENTIAL_WRITES);
    if (s_begin_result != ESP_OK) {
        return s_begin_result;
    }
    *out_handle = 7;
    s_open++;
    s_begins++;
    s_written = 0;
    return ESP_OK;
}

esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *data, size_t size)
{
    assert(handle == 7 && s_open == 1 && s_written + size <= SLOT_SIZE);
    memcpy(s_flash + s_written, data, size);
    s_written += size;
    return s_write_result;
}

esp_err_t esp_ota_end(esp_ota_handle_t handle)
{
    assert(handle == 7 && s_open == 1);
    s_open--;
    return s_end_result;
}

esp_err_t esp_ota_abort(esp_ota_handle_t handle)
{
    assert(handle == 7 && s_open == 1);
    s_open--;
    return ESP_OK;
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition)
{
    assert(partition == &s_other && s_open == 0);
    if (s_boot_result != ESP_OK) {
        return s_boot_result;
    }
    s_boot_changes++;
    return ESP_OK;
}

static uint8_t s_file[SLOT_SIZE + PART];

static firmware_update_handle_t reset(void)
{
    s_written = 0;
    s_open = s_begins = s_boot_changes = 0;
    s_on_trial = s_has_rejected = false;
    s_has_slot = true;
    s_begin_result = s_write_result = s_end_result = s_boot_result = ESP_OK;

    for (size_t i = 0; i < sizeof(s_file); i++) {
        s_file[i] = (uint8_t)(i * 31);
    }
    const esp_image_header_t header = {.magic = ESP_IMAGE_HEADER_MAGIC, .chip_id = CONFIG_IDF_FIRMWARE_CHIP_ID};
    memcpy(s_file, &header, sizeof(header));
    memcpy(s_file + 32, &s_app, sizeof(s_app));

    firmware_update_handle_t update = firmware_update_create();
    assert(update);
    return update;
}

static gateway_firmware_result_t send(firmware_update_handle_t update, size_t size)
{
    gateway_firmware_result_t result = GATEWAY_FIRMWARE_OK;
    for (size_t at = 0; at < size && result == GATEWAY_FIRMWARE_OK; at += PART) {
        result = firmware_update_write(update, s_file + at, size - at < PART ? size - at : PART);
    }
    return result;
}

static void test_good_image_is_installed_once(void)
{
    firmware_update_handle_t update = reset();
    assert(!firmware_update_in_progress(update));
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(s_boot_changes == 0 && firmware_update_in_progress(update));
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_OK);
    /* Until the restart. */
    assert(firmware_update_in_progress(update));
    assert(s_boot_changes == 1 && s_open == 0);
    assert(s_written == SLOT_SIZE && memcmp(s_flash, s_file, SLOT_SIZE) == 0);
    /* Another upload before the restart would overwrite the firmware that is about to start. */
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_RESTARTING);
    assert(s_begins == 1);
    firmware_update_destroy(update);
}

static void test_upload_is_refused_before_it_starts(void)
{
    firmware_update_handle_t update = reset();
    assert(firmware_update_begin(update, SLOT_SIZE + 1) == GATEWAY_FIRMWARE_TOO_LARGE);
    assert(firmware_update_begin(update, 0) == GATEWAY_FIRMWARE_WRONG_IMAGE);
    assert(firmware_update_begin(update, FIRMWARE_UPDATE_HEAD_LEN - 1) == GATEWAY_FIRMWARE_WRONG_IMAGE);
    s_on_trial = true;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_ON_TRIAL);
    s_on_trial = false;
    s_has_slot = false;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_FAILED);
    /* Nothing was started, so a part is not accepted either. */
    assert(firmware_update_write(update, s_file, PART) == GATEWAY_FIRMWARE_FAILED);
    assert(s_begins == 0);
    firmware_update_destroy(update);
}

static void check_foreign(size_t offset)
{
    firmware_update_handle_t update = reset();
    s_file[offset] ^= 1;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_WRONG_IMAGE);
    assert(s_begins == 0 && !firmware_update_in_progress(update));
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_DAMAGED && s_boot_changes == 0);
    firmware_update_destroy(update);
}

static void test_foreign_image_erases_nothing(void)
{
    check_foreign(0);   /* image magic */
    check_foreign(12);  /* chip */
    check_foreign(32);  /* description magic */
    check_foreign(80);  /* project name */
}

static void test_interrupted_upload_can_be_repeated(void)
{
    firmware_update_handle_t update = reset();
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, 2 * PART) == GATEWAY_FIRMWARE_OK);
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_DAMAGED);
    assert(s_open == 0 && s_boot_changes == 0);

    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, PART) == GATEWAY_FIRMWARE_OK);
    firmware_update_abort(update);
    assert(s_open == 0 && !firmware_update_in_progress(update));

    /* Begin drops an upload that nobody finished. */
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, PART) == GATEWAY_FIRMWARE_OK);
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(s_open == 0);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_OK && s_boot_changes == 1);
    firmware_update_destroy(update);
}

static void test_flash_errors_and_damage_keep_the_running_firmware(void)
{
    firmware_update_handle_t update = reset();
    s_write_result = ESP_FAIL;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_FAILED);
    assert(s_open == 0);
    s_write_result = ESP_OK;

    s_end_result = ESP_ERR_OTA_VALIDATE_FAILED;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_DAMAGED);
    assert(!firmware_update_in_progress(update));

    s_end_result = ESP_FAIL;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_FAILED);
    s_end_result = ESP_OK;

    s_begin_result = ESP_ERR_NO_MEM;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_FAILED);
    assert(s_open == 0);
    s_begin_result = ESP_OK;

    /* The new firmware could not be selected, so it must not count as installed. */
    s_boot_result = ESP_FAIL;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(firmware_update_finish(update) == GATEWAY_FIRMWARE_FAILED);
    s_boot_result = ESP_OK;

    /* More data than announced. */
    assert(firmware_update_begin(update, PART) == GATEWAY_FIRMWARE_OK);
    assert(send(update, 2 * PART) == GATEWAY_FIRMWARE_FAILED);
    assert(s_open == 0 && s_boot_changes == 0);
    firmware_update_destroy(update);
}

static void test_info_tells_about_a_returned_firmware(void)
{
    firmware_update_handle_t update = reset();
    gateway_firmware_info_t info;
    firmware_update_get_info(update, &info);
    assert(strcmp(info.version, "v1 (0abcdef0)") == 0);
    assert(!info.on_trial && !info.returned && info.returned_from_version[0] == '\0');
    firmware_update_destroy(update);

    (void)reset();
    s_has_rejected = true;
    update = firmware_update_create();
    s_on_trial = true;
    firmware_update_get_info(update, &info);
    assert(info.on_trial && info.returned && strcmp(info.returned_from_version, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx (0abcdef0)") == 0);
    s_on_trial = false;

    /* A refused file changes nothing; a started upload overwrites the rejected firmware. */
    s_file[0] = 0;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, PART) == GATEWAY_FIRMWARE_WRONG_IMAGE);
    firmware_update_get_info(update, &info);
    assert(info.returned);
    s_file[0] = ESP_IMAGE_HEADER_MAGIC;
    assert(firmware_update_begin(update, SLOT_SIZE) == GATEWAY_FIRMWARE_OK);
    assert(send(update, PART) == GATEWAY_FIRMWARE_OK);
    firmware_update_get_info(update, &info);
    assert(!info.returned && info.returned_from_version[0] == '\0');
    firmware_update_destroy(update);
}

int main(void)
{
    test_good_image_is_installed_once();
    test_upload_is_refused_before_it_starts();
    test_foreign_image_erases_nothing();
    test_interrupted_upload_can_be_repeated();
    test_flash_errors_and_damage_keep_the_running_firmware();
    test_info_tells_about_a_returned_firmware();
    printf("Host tests passed: firmware_update_host_test\n");
    return 0;
}
