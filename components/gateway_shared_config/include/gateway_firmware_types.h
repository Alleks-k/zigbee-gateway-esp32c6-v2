#pragma once

#include <stdbool.h>

#define GATEWAY_FIRMWARE_TEXT_LEN 33

typedef enum {
    GATEWAY_FIRMWARE_OK = 0,
    GATEWAY_FIRMWARE_TOO_LARGE,
    GATEWAY_FIRMWARE_WRONG_IMAGE, /* not a firmware of this gateway */
    GATEWAY_FIRMWARE_DAMAGED,
    GATEWAY_FIRMWARE_ON_TRIAL,   /* the running firmware is not confirmed yet, so the other copy must stay */
    GATEWAY_FIRMWARE_NEEDS_WIFI, /* a new firmware is confirmed only after it joins the Wi-Fi network */
    GATEWAY_FIRMWARE_RESTARTING, /* an update is already installed */
    GATEWAY_FIRMWARE_FAILED,     /* flash error, no memory */
} gateway_firmware_result_t;

typedef struct {
    char version[GATEWAY_FIRMWARE_TEXT_LEN];
    char built[GATEWAY_FIRMWARE_TEXT_LEN];
    bool on_trial;
    bool returned; /* the last update did not work and the previous firmware is back */
    char returned_from_version[GATEWAY_FIRMWARE_TEXT_LEN];
} gateway_firmware_info_t;
