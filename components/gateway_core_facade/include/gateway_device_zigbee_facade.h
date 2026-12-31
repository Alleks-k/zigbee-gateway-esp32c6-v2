#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "gateway_runtime_types.h"

struct zigbee_service;
typedef struct zigbee_service *zigbee_service_handle_t;

esp_err_t gateway_device_zigbee_send_on_off(zigbee_service_handle_t handle, uint16_t short_addr, uint8_t endpoint,
                                            uint8_t on_off);
esp_err_t gateway_device_zigbee_get_network_status(zigbee_service_handle_t handle, zigbee_network_status_t *out_status);
gateway_on_off_state_t gateway_device_zigbee_get_on_off(zigbee_service_handle_t handle, uint16_t short_addr);
esp_err_t gateway_device_zigbee_send_level(zigbee_service_handle_t handle, uint16_t short_addr, uint8_t level);
uint8_t gateway_device_zigbee_get_level(zigbee_service_handle_t handle, uint16_t short_addr);
int gateway_device_zigbee_get_devices_snapshot(zigbee_service_handle_t handle, zb_device_t *out_devices, int max_devices);
int gateway_device_zigbee_get_neighbor_lqi_snapshot(zigbee_service_handle_t handle, zigbee_neighbor_lqi_t *out_neighbors,
                                                    int max_neighbors);
esp_err_t gateway_device_zigbee_get_cached_lqi_snapshot(zigbee_service_handle_t handle, zigbee_neighbor_lqi_t *out_neighbors,
                                                        int max_neighbors, int *out_count, zigbee_lqi_source_t *out_source,
                                                        uint64_t *out_updated_ms);
esp_err_t gateway_device_zigbee_permit_join(zigbee_service_handle_t handle, uint8_t duration_seconds);
esp_err_t gateway_device_zigbee_delete_device(zigbee_service_handle_t handle, uint16_t short_addr);
esp_err_t gateway_device_zigbee_rename_device(zigbee_service_handle_t handle, uint16_t short_addr, const char *name);
