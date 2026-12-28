#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gateway_firmware_types.h"

/*
 * Writes a new firmware into the slot that is not running. The running firmware and the choice of slot stay as they are
 * until firmware_update_finish() succeeds. Not thread-safe: call only from the HTTP server task, unless noted.
 */
typedef struct firmware_update *firmware_update_handle_t;

/* The first part of the file must hold at least this much. */
#define FIRMWARE_UPDATE_HEAD_LEN 288

firmware_update_handle_t firmware_update_create(void);
void firmware_update_destroy(firmware_update_handle_t handle);

void firmware_update_get_info(firmware_update_handle_t handle, gateway_firmware_info_t *out);

/* An unfinished earlier upload is dropped. */
gateway_firmware_result_t firmware_update_begin(firmware_update_handle_t handle, size_t size);
/* After an error the upload is over; no abort is needed. */
gateway_firmware_result_t firmware_update_write(firmware_update_handle_t handle, const uint8_t *data, size_t len);
/* On success the new firmware runs after the next restart. */
gateway_firmware_result_t firmware_update_finish(firmware_update_handle_t handle);
void firmware_update_abort(firmware_update_handle_t handle);
/* A new firmware is being written, or is ready and waits for the restart. From any task. */
bool firmware_update_in_progress(firmware_update_handle_t handle);
