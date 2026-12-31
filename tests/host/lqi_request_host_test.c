/* Runs the LQI refresh against a simulated SDK that answers, answers late, or does not call back at all. */
#include <assert.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "device_service.h"
#include "esp_timer.h"
#include "esp_zigbee_core.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nwk/esp_zigbee_nwk.h"
#include "state_store.h"
#include "zdo/esp_zigbee_zdo_command.h"
#include "zigbee_service.h"

typedef enum {
    SDK_ANSWERS,
    SDK_HAS_NO_BUFFER, /* returns without calling back, ever */
    SDK_ANSWERS_AT_TIMEOUT,
    SDK_REPORTS_TIMEOUT,
    SDK_ANSWERS_LATE, /* during the next request */
} sdk_mode_t;

struct test_semaphore {
    int count;
};

static sdk_mode_t g_mode;
static int g_requests;
static int g_live_blocks;
static bool g_locked;
static bool g_lock_fails;
static uint8_t g_table_size = 5;
static bool g_nested_refresh;
static zigbee_service_handle_t g_service;
static struct {
    esp_zb_zdo_mgmt_lqi_rsp_callback_t cb;
    void *ctx;
    uint8_t start_index;
} g_waiting;

void *__real_calloc(size_t count, size_t size);
void __real_free(void *ptr);

void *__wrap_calloc(size_t count, size_t size)
{
    g_live_blocks++;
    return __real_calloc(count, size);
}

void __wrap_free(void *ptr)
{
    if (ptr) {
        g_live_blocks--;
        memset(ptr, 0xA5, malloc_usable_size(ptr)); /* so that a use after free is noticed */
    }
    __real_free(ptr);
}

static void answer(void)
{
    esp_zb_zdo_neighbor_table_list_record_t records[2] = {0};
    esp_zb_zdo_mgmt_lqi_rsp_t rsp = {
        .neighbor_table_entries = g_table_size,
        .start_index = g_waiting.start_index,
        .neighbor_table_list = records,
    };
    for (uint8_t i = g_waiting.start_index; i < g_table_size && rsp.neighbor_table_list_count < 2; i++) {
        records[rsp.neighbor_table_list_count].network_addr = (uint16_t)(0x100 + i);
        records[rsp.neighbor_table_list_count++].lqi = (uint8_t)(200 + i);
    }
    esp_zb_zdo_mgmt_lqi_rsp_callback_t cb = g_waiting.cb;
    g_waiting.cb = NULL;
    cb(&rsp, g_waiting.ctx);
}

void esp_zb_zdo_mgmt_lqi_req(esp_zb_zdo_mgmt_lqi_req_param_t *req, esp_zb_zdo_mgmt_lqi_rsp_callback_t cb, void *user_ctx)
{
    assert(g_locked);
    g_requests++;
    if (g_waiting.cb) {
        answer(); /* the late answer to the previous request */
    }
    if (g_mode == SDK_HAS_NO_BUFFER) {
        return;
    }
    g_waiting.cb = cb;
    g_waiting.ctx = user_ctx;
    g_waiting.start_index = req->start_index;
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return calloc(1, sizeof(struct test_semaphore));
}

void vSemaphoreDelete(SemaphoreHandle_t sem)
{
    free(sem);
}

int xSemaphoreGive(SemaphoreHandle_t sem)
{
    sem->count = 1;
    return pdTRUE;
}

int xSemaphoreTake(SemaphoreHandle_t sem, uint32_t ticks)
{
    assert(!g_locked);
    if (g_nested_refresh) {
        zigbee_neighbor_lqi_t items[4];
        int count = 0;
        g_nested_refresh = false;
        assert(zigbee_service_refresh_neighbor_lqi_snapshot(g_service, items, 4, &count) == ESP_ERR_INVALID_STATE);
    }
    if (sem->count == 0 && g_waiting.cb && ticks != portMAX_DELAY) {
        if (g_mode == SDK_ANSWERS) {
            answer();
        } else if (g_mode == SDK_REPORTS_TIMEOUT) {
            esp_zb_zdo_mgmt_lqi_rsp_t rsp = {.status = 0x85};
            esp_zb_zdo_mgmt_lqi_rsp_callback_t cb = g_waiting.cb;
            g_waiting.cb = NULL;
            cb(&rsp, g_waiting.ctx);
        } else if (g_mode == SDK_ANSWERS_AT_TIMEOUT) {
            answer();
            return pdFALSE;
        }
    }
    if (sem->count == 0) {
        assert(ticks != portMAX_DELAY);
        return pdFALSE;
    }
    sem->count = 0;
    return pdTRUE;
}

bool esp_zb_lock_acquire(uint32_t ticks)
{
    (void)ticks;
    assert(!g_locked);
    g_locked = !g_lock_fails;
    return g_locked;
}

void esp_zb_lock_release(void)
{
    assert(g_locked);
    g_locked = false;
}

esp_err_t esp_zb_bdb_open_network(uint8_t seconds)
{
    (void)seconds;
    return ESP_OK;
}

esp_err_t esp_zb_nwk_get_next_neighbor(esp_zb_nwk_info_iterator_t *iterator, esp_zb_nwk_neighbor_info_t *info)
{
    (void)iterator;
    (void)info;
    return ESP_ERR_NOT_FOUND;
}

int64_t esp_timer_get_time(void)
{
    return 1000000;
}

gateway_status_t gateway_state_get_network(gateway_state_handle_t handle, gateway_network_state_t *out_state)
{
    (void)handle;
    *out_state = (gateway_network_state_t){.zigbee_started = true};
    return GATEWAY_STATUS_OK;
}

gateway_status_t gateway_state_update_lqi(gateway_state_handle_t handle, uint16_t short_addr, int lqi, int rssi,
                                          gateway_lqi_source_t source, uint64_t updated_ms)
{
    (void)handle;
    (void)short_addr;
    (void)lqi;
    (void)rssi;
    (void)source;
    (void)updated_ms;
    return GATEWAY_STATUS_OK;
}

int gateway_state_get_lqi_snapshot(gateway_state_handle_t handle, gateway_lqi_cache_entry_t *out, size_t max_items)
{
    (void)handle;
    (void)out;
    (void)max_items;
    return 0;
}

int device_service_get_snapshot(device_service_handle_t handle, zb_device_t *out, size_t max_items)
{
    (void)handle;
    (void)out;
    (void)max_items;
    return 0;
}

uint8_t device_service_get_level(device_service_handle_t handle, uint16_t short_addr)
{
    (void)handle;
    (void)short_addr;
    return GATEWAY_LEVEL_NONE;
}

gateway_on_off_state_t device_service_get_on_off(device_service_handle_t handle, uint16_t short_addr)
{
    (void)handle;
    (void)short_addr;
    return GATEWAY_ON_OFF_UNKNOWN;
}

static esp_err_t refresh(sdk_mode_t mode)
{
    zigbee_neighbor_lqi_t items[8];
    int count = -1;
    g_mode = mode;
    esp_err_t ret = zigbee_service_refresh_neighbor_lqi_snapshot(g_service, items, 8, &count);
    if (ret == ESP_OK) {
        assert(count == g_table_size);
        for (int i = 0; i < count; i++) {
            assert(items[i].short_addr == 0x100 + i && items[i].lqi == 200 + i);
        }
    } else {
        assert(count == 0);
    }
    return ret;
}

int main(void)
{
    printf("Running host tests: lqi_request_host_test\n");
    int dummy = 0;
    zigbee_service_init_params_t params = {
        .device_service = (device_service_handle_t)&dummy,
        .gateway_state = (gateway_state_handle_t)&dummy,
    };
    assert(zigbee_service_create(&params, &g_service) == ESP_OK);
    int blocks = g_live_blocks;

    /* Three pages. */
    assert(refresh(SDK_ANSWERS) == ESP_OK && g_requests == 3);
    assert(g_live_blocks == blocks);

    for (int i = 0; i < 100; i++) {
        assert(refresh(SDK_HAS_NO_BUFFER) == ESP_ERR_TIMEOUT);
        assert(refresh(SDK_REPORTS_TIMEOUT) == ESP_FAIL);
        assert(g_live_blocks == blocks);
    }
    assert(refresh(SDK_ANSWERS) == ESP_OK);

    /* The answer arrives in the moment the waiting task gives up. */
    assert(refresh(SDK_ANSWERS_AT_TIMEOUT) == ESP_OK);

    /* An answer to a request that was given up does not touch the next one. */
    for (int i = 0; i < 100; i++) {
        assert(refresh(SDK_ANSWERS_LATE) == ESP_ERR_TIMEOUT);
        assert(g_live_blocks == blocks);
    }
    assert(refresh(SDK_ANSWERS) == ESP_OK);

    /* The answer arrives when no refresh is running and the memory of the old one is free. */
    assert(refresh(SDK_ANSWERS_LATE) == ESP_ERR_TIMEOUT);
    answer();
    assert(refresh(SDK_ANSWERS) == ESP_OK);
    assert(refresh(SDK_ANSWERS_LATE) == ESP_ERR_TIMEOUT);
    assert(refresh(SDK_HAS_NO_BUFFER) == ESP_ERR_TIMEOUT);

    g_lock_fails = true;
    assert(refresh(SDK_ANSWERS) == ESP_ERR_TIMEOUT);
    g_lock_fails = false;

    /* Only one refresh at a time. */
    g_nested_refresh = true;
    assert(refresh(SDK_ANSWERS) == ESP_OK && !g_nested_refresh);

    assert(g_live_blocks == blocks);
    zigbee_service_destroy(g_service);
    printf("Host tests passed: lqi_request_host_test\n");
    return 0;
}
