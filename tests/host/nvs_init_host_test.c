/* An NVS partition that cannot be used is erased once; other errors are passed on without erasing anything. */
#include <assert.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"
#include "storage_kv.h"
#include "storage_partitions.h"

static esp_err_t g_init_results[2];
static int g_inits;
static int g_erases;
static esp_err_t g_erase_result;

esp_err_t nvs_flash_init(void)
{
    assert(g_inits < 2);
    return g_init_results[g_inits++];
}

esp_err_t nvs_flash_erase(void)
{
    g_erases++;
    return g_erase_result;
}

esp_err_t storage_kv_erase_partition(const char *partition_label, bool *out_found)
{
    (void)partition_label;
    (void)out_found;
    return ESP_OK;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return NULL;
}

int xSemaphoreGive(SemaphoreHandle_t sem)
{
    (void)sem;
    return pdTRUE;
}

int xSemaphoreTake(SemaphoreHandle_t sem, uint32_t ticks)
{
    (void)sem;
    (void)ticks;
    return pdTRUE;
}

static void check(esp_err_t first, esp_err_t erase, esp_err_t second, esp_err_t expected, int inits, int erases)
{
    g_init_results[0] = first;
    g_init_results[1] = second;
    g_erase_result = erase;
    g_inits = 0;
    g_erases = 0;
    assert(storage_partitions_init_nvs() == expected);
    assert(g_inits == inits && g_erases == erases);
}

int main(void)
{
    printf("Running host tests: nvs_init_host_test\n");
    check(ESP_OK, ESP_OK, ESP_OK, ESP_OK, 1, 0);
    check(ESP_ERR_NVS_NO_FREE_PAGES, ESP_OK, ESP_OK, ESP_OK, 2, 1);
    check(ESP_ERR_NVS_NEW_VERSION_FOUND, ESP_OK, ESP_OK, ESP_OK, 2, 1);
    check(ESP_ERR_NVS_NO_FREE_PAGES, ESP_FAIL, ESP_OK, ESP_FAIL, 1, 1);
    check(ESP_ERR_NVS_NO_FREE_PAGES, ESP_OK, ESP_ERR_NVS_NO_FREE_PAGES, ESP_ERR_NVS_NO_FREE_PAGES, 2, 1);
    check(ESP_ERR_NO_MEM, ESP_OK, ESP_OK, ESP_ERR_NO_MEM, 1, 0);
    printf("Host tests passed: nvs_init_host_test\n");
    return 0;
}
