#include "gateway_update_check.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gateway_update_rules.h"
#include "lwip/sockets.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <string.h>

#define CHECK_PERIOD_MS 10000
#define PAGE_TIMEOUT_S 5
/* Above every task that could spin, below Wi-Fi and TCP/IP being starved for long: each step takes milliseconds. */
#define CHECK_TASK_PRIORITY 15

static const char *TAG = "UPDATE_CHECK";
static _Atomic(gateway_state_handle_t) s_gateway_state;

static bool wait_connected(int sock)
{
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(sock, &writable);
    struct timeval timeout = {.tv_sec = PAGE_TIMEOUT_S};
    if (select(sock + 1, NULL, &writable, NULL, &timeout) != 1) {
        return false;
    }
    int error = 0;
    socklen_t len = sizeof(error);
    return getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0;
}

/* The favicon is the last route the web server registers and needs no sign-in, so an answer means the page works. */
static bool web_server_answers(void)
{
    static const char request[] = "GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    static const char expected[] = "HTTP/1.1 204";
    const struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(80),
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        return false;
    }
    bool ok = false;
    int flags = fcntl(sock, F_GETFL, 0);
    /* A blocking connect could wait for minutes. */
    if (fcntl(sock, F_SETFL, flags | O_NONBLOCK) == 0 &&
        (connect(sock, (const struct sockaddr *)&address, sizeof(address)) == 0 || errno == EINPROGRESS) &&
        wait_connected(sock) && fcntl(sock, F_SETFL, flags) == 0) {
        const struct timeval timeout = {.tv_sec = PAGE_TIMEOUT_S};
        char answer[sizeof(expected) - 1];
        ok = setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
             setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0 &&
             send(sock, request, sizeof(request) - 1, 0) == (ssize_t)(sizeof(request) - 1) &&
             recv(sock, answer, sizeof(answer), MSG_WAITALL) == (ssize_t)sizeof(answer) &&
             memcmp(answer, expected, sizeof(answer)) == 0;
    }
    close(sock);
    return ok;
}

static bool gateway_works(void)
{
    gateway_state_handle_t state = atomic_load(&s_gateway_state);
    if (!state) {
        return false;
    }
    gateway_wifi_state_t wifi = {0};
    gateway_network_state_t network = {0};
    bool wifi_ok = gateway_state_get_wifi(state, &wifi) == GATEWAY_STATUS_OK && wifi.sta_connected;
    bool zigbee_ok = gateway_state_get_network(state, &network) == GATEWAY_STATUS_OK && network.zigbee_started;
    bool page_ok = wifi_ok && zigbee_ok && web_server_answers();
    if (!page_ok) {
        ESP_LOGW(TAG, "New firmware is not working yet: Wi-Fi %d, Zigbee %d, page %d", wifi_ok, zigbee_ok, page_ok);
    }
    return page_ok;
}

static void keep_firmware(void)
{
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to confirm the new firmware: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "New firmware works and is kept");
    }
}

static void update_check_task(void *arg)
{
    (void)arg;
    gateway_update_rules_t rules = {0};
    gateway_update_verdict_t verdict;
    do {
        vTaskDelay(pdMS_TO_TICKS(CHECK_PERIOD_MS));
        bool works = gateway_works();
        verdict = gateway_update_rules_step(&rules, esp_timer_get_time() / 1000, works);
    } while (verdict == GATEWAY_UPDATE_WAIT);

    if (verdict == GATEWAY_UPDATE_ROLL_BACK) {
        ESP_LOGE(TAG, "New firmware does not work: returning to the previous one");
        esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
        /* Only reached when there is nothing to return to. Left unconfirmed, the next reset would discard this one. */
        ESP_LOGE(TAG, "Cannot return to the previous firmware: %s", esp_err_to_name(err));
    }
    keep_firmware();
    vTaskDelete(NULL);
}

esp_err_t gateway_update_check_start(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "First start of a new firmware: it is kept only if it works");
    return xTaskCreate(update_check_task, "update_check", 4096, NULL, CHECK_TASK_PRIORITY, NULL) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

void gateway_update_check_set_state(gateway_state_handle_t gateway_state)
{
    atomic_store(&s_gateway_state, gateway_state);
}
