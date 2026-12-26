#include "storage_partitions.h"

#include "storage_kv.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"

static const char *TAG = "STORAGE";

static SemaphoreHandle_t s_partitions_mutex = NULL;

static esp_err_t partitions_lock(void)
{
    if (s_partitions_mutex == NULL) {
        s_partitions_mutex = xSemaphoreCreateMutex();
        if (s_partitions_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    xSemaphoreTake(s_partitions_mutex, portMAX_DELAY);
    return ESP_OK;
}

static void partitions_unlock(void)
{
    if (s_partitions_mutex != NULL) {
        xSemaphoreGive(s_partitions_mutex);
    }
}

esp_err_t storage_partitions_erase_zigbee_storage(void)
{
    esp_err_t err = partitions_lock();
    if (err != ESP_OK) {
        return err;
    }
    err = storage_kv_erase_partition("zb_storage", NULL);
    partitions_unlock();
    return err;
}

esp_err_t storage_partitions_erase_zigbee_factory(void)
{
    esp_err_t err = partitions_lock();
    if (err != ESP_OK) {
        return err;
    }
    err = storage_kv_erase_partition("zb_fct", NULL);
    partitions_unlock();
    return err;
}

/* These two errors are permanent until the partition is erased, so failing here would mean a reboot loop. */
esp_err_t storage_partitions_init_nvs(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGE(TAG, "NVS is unusable (%s): erasing it. Wi-Fi settings, passwords and device list are lost", esp_err_to_name(ret));
        ret = nvs_flash_erase();
        if (ret == ESP_OK) {
            ret = nvs_flash_init();
        }
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(ret));
    }
    return ret;
}
