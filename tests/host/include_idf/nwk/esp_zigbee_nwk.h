#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef uint16_t esp_zb_nwk_info_iterator_t;
#define ESP_ZB_NWK_INFO_ITERATOR_INIT 0

typedef struct {
    uint16_t short_addr;
    uint8_t depth;
    uint8_t relationship;
    uint8_t lqi;
    int8_t rssi;
} esp_zb_nwk_neighbor_info_t;

esp_err_t esp_zb_nwk_get_next_neighbor(esp_zb_nwk_info_iterator_t *iterator, esp_zb_nwk_neighbor_info_t *info);
