#pragma once

/* The part of the Zigbee SDK used by gateway_zigbee_runtime_on_off.c, for host tests. */

#include <stdint.h>

#include "esp_err.h"

typedef uint8_t esp_zb_ieee_addr_t[8];
typedef int esp_zb_zdp_status_t;
typedef int esp_zb_core_action_callback_id_t;
typedef void (*esp_zb_callback_t)(uint8_t param);
typedef void (*esp_zb_zdo_match_desc_callback_t)(esp_zb_zdp_status_t status, uint16_t addr, uint8_t endpoint, void *ctx);
typedef void (*esp_zb_zdo_bind_callback_t)(esp_zb_zdp_status_t status, void *ctx);

#define ESP_ZB_ZDP_STATUS_SUCCESS 0
#define ESP_ZB_ZDP_STATUS_TIMEOUT 0x85
#define ESP_ZB_AF_HA_PROFILE_ID 0x0104
#define ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT 2
#define ESP_ZB_ZCL_CLUSTER_ID_ON_OFF 6
#define ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID 0
#define ESP_ZB_ZCL_ATTR_TYPE_BOOL 0x10
#define ESP_ZB_ZCL_ATTR_TYPE_U8 0x20
#define ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL 8
#define ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID 0
#define ESP_ZB_ZCL_ADDR_TYPE_SHORT 0
#define ESP_ZB_ZCL_REPORT_DIRECTION_SEND 0
#define ESP_ZB_ZDO_BIND_DST_ADDR_MODE_64_BIT_EXTENDED 3

typedef union {
    uint16_t addr_short;
    esp_zb_ieee_addr_t addr_long;
} esp_zb_addr_u;

typedef struct {
    esp_zb_addr_u dst_addr_u;
    uint8_t dst_endpoint;
    uint8_t src_endpoint;
} esp_zb_zcl_basic_cmd_t;

typedef struct {
    esp_zb_zcl_basic_cmd_t zcl_basic_cmd;
    int address_mode;
    uint16_t clusterID;
    uint8_t attr_number;
    uint16_t *attr_field;
} esp_zb_zcl_read_attr_cmd_t;

typedef struct {
    int direction;
    uint16_t attributeID;
    uint8_t attrType;
    uint16_t min_interval;
    uint16_t max_interval;
    void *reportable_change;
} esp_zb_zcl_config_report_record_t;

typedef struct {
    esp_zb_zcl_basic_cmd_t zcl_basic_cmd;
    int address_mode;
    uint16_t clusterID;
    uint16_t record_number;
    esp_zb_zcl_config_report_record_t *record_field;
} esp_zb_zcl_config_report_cmd_t;

typedef struct {
    esp_zb_ieee_addr_t src_address;
    uint8_t src_endp;
    uint16_t cluster_id;
    uint8_t dst_addr_mode;
    esp_zb_addr_u dst_address_u;
    uint8_t dst_endp;
    uint16_t req_dst_addr;
} esp_zb_zdo_bind_req_param_t;

typedef struct {
    uint16_t dst_nwk_addr;
    uint16_t addr_of_interest;
    uint16_t profile_id;
    uint8_t num_in_clusters;
    uint8_t num_out_clusters;
    uint16_t *cluster_list;
} esp_zb_zdo_match_desc_req_param_t;

typedef struct {
    uint8_t addr_type;
    union {
        uint16_t short_addr;
        esp_zb_ieee_addr_t ieee_addr;
    } u;
} esp_zb_zcl_addr_t;

typedef struct {
    uint16_t id;
    struct {
        uint8_t type;
        uint16_t size;
        void *value;
    } data;
} esp_zb_zcl_attribute_t;

uint8_t esp_zb_zcl_read_attr_cmd_req(esp_zb_zcl_read_attr_cmd_t *cmd);
uint8_t esp_zb_zcl_config_report_cmd_req(esp_zb_zcl_config_report_cmd_t *cmd);
void esp_zb_zdo_device_bind_req(esp_zb_zdo_bind_req_param_t *req, esp_zb_zdo_bind_callback_t cb, void *ctx);
esp_err_t esp_zb_zdo_match_cluster(esp_zb_zdo_match_desc_req_param_t *param, esp_zb_zdo_match_desc_callback_t cb, void *ctx);
void esp_zb_get_long_address(esp_zb_ieee_addr_t addr);
void esp_zb_scheduler_alarm(esp_zb_callback_t cb, uint8_t param, uint32_t time);
void esp_zb_scheduler_alarm_cancel(esp_zb_callback_t cb, uint8_t param);
