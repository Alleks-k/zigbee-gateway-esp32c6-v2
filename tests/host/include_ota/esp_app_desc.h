#pragma once

#include <stdint.h>

#define ESP_APP_DESC_MAGIC_WORD 0xABCD5432

/* Same layout as in ESP-IDF up to idf_ver, and the same size. */
typedef struct {
    uint32_t magic_word;
    uint32_t secure_version;
    uint32_t reserv1[2];
    char version[32];
    char project_name[32];
    char time[16];
    char date[16];
    char idf_ver[32];
    uint8_t rest[112];
} esp_app_desc_t;

_Static_assert(sizeof(esp_app_desc_t) == 256, "application description layout");

const esp_app_desc_t *esp_app_get_description(void);
