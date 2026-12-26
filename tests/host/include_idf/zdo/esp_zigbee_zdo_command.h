#pragma once

#include <stdint.h>

typedef struct {
    uint8_t start_index;
    uint16_t dst_addr;
} esp_zb_zdo_mgmt_lqi_req_param_t;

typedef struct {
    uint16_t network_addr;
    uint8_t relationship;
    uint8_t depth;
    uint8_t lqi;
} esp_zb_zdo_neighbor_table_list_record_t;

typedef struct {
    int status;
    uint8_t neighbor_table_entries;
    uint8_t start_index;
    uint8_t neighbor_table_list_count;
    esp_zb_zdo_neighbor_table_list_record_t *neighbor_table_list;
} esp_zb_zdo_mgmt_lqi_rsp_t;

typedef void (*esp_zb_zdo_mgmt_lqi_rsp_callback_t)(const esp_zb_zdo_mgmt_lqi_rsp_t *rsp, void *user_ctx);

void esp_zb_zdo_mgmt_lqi_req(esp_zb_zdo_mgmt_lqi_req_param_t *req, esp_zb_zdo_mgmt_lqi_rsp_callback_t cb, void *user_ctx);
