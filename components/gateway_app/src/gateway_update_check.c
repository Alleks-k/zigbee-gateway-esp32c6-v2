#include "gateway_update_check.h"

#include "driver/gptimer.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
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
/* Above most tasks, so that a busy one does not delay the check. The hard deadline covers the rest. */
#define CHECK_TASK_PRIORITY 15

static const char *TAG = "UPDATE_CHECK";
static _Atomic(gateway_state_handle_t) s_gateway_state;
static _Atomic(gateway_zigbee_runtime_handle_t) s_zigbee_runtime;
static gptimer_handle_t s_hard_deadline;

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
    bool wifi_ok = gateway_state_get_wifi(state, &wifi) == GATEWAY_STATUS_OK && wifi.sta_connected;
    bool zigbee_ok = gateway_zigbee_runtime_network_works(atomic_load(&s_zigbee_runtime));
    bool page_ok = wifi_ok && zigbee_ok && web_server_answers();
    if (!page_ok) {
        ESP_LOGW(TAG, "New firmware is not working yet: Wi-Fi %d, Zigbee %d, page %d", wifi_ok, zigbee_ok, page_ok);
    }
    return page_ok;
}

/*
 * The check and everything it calls can hang, and a busy task can starve it, so the last resort is an interrupt. The
 * reset itself returns to the previous firmware.
 */
static bool hard_deadline_reached(gptimer_handle_t timer, const gptimer_alarm_event_data_t *event, void *arg)
{
    (void)timer;
    (void)event;
    (void)arg;
    esp_system_abort("New firmware is stuck: returning to the previous one");
    return false;
}

static esp_err_t start_hard_deadline(void)
{
    const gptimer_config_t config = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,
    };
    const gptimer_event_callbacks_t callbacks = {.on_alarm = hard_deadline_reached};
    const gptimer_alarm_config_t alarm = {.alarm_count = GATEWAY_UPDATE_HARD_DEADLINE_MS * 1000};
    esp_err_t err = gptimer_new_timer(&config, &s_hard_deadline);
    if (err == ESP_OK) {
        err = gptimer_register_event_callbacks(s_hard_deadline, &callbacks, NULL);
    }
    if (err == ESP_OK) {
        err = gptimer_set_alarm_action(s_hard_deadline, &alarm);
    }
    if (err == ESP_OK) {
        err = gptimer_enable(s_hard_deadline);
    }
    return err == ESP_OK ? gptimer_start(s_hard_deadline) : err;
}

static void keep_firmware(void)
{
    (void)gptimer_stop(s_hard_deadline);
    (void)gptimer_disable(s_hard_deadline);
    (void)gptimer_del_timer(s_hard_deadline);
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to confirm the new firmware: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "New firmware is kept");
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

bool gateway_update_check_on_trial(void)
{
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

esp_err_t gateway_update_check_start(void)
{
    if (!gateway_update_check_on_trial()) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "First start of a new firmware: it is kept only if it works");
    esp_err_t err = start_hard_deadline();
    if (err != ESP_OK) {
        return err;
    }
    return xTaskCreate(update_check_task, "update_check", 4096, NULL, CHECK_TASK_PRIORITY, NULL) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

void gateway_update_check_set_sources(gateway_state_handle_t gateway_state,
                                      gateway_zigbee_runtime_handle_t zigbee_runtime)
{
    atomic_store(&s_zigbee_runtime, zigbee_runtime);
    atomic_store(&s_gateway_state, gateway_state);
}
