#include "unity.h"
#include "api_handlers.h"
#include "health_json_builder.h"
#include "status_json_builder.h"
#include "api_contracts.h"
#include "api_usecases.h"
#include "lqi_json_mapper.h"
#include "error_ring.h"
#include "device_service.h"
#include "gateway_status.h"
#include "gateway_persistence_adapter.h"
#include "gateway_wifi_system_facade.h"
#include "state_store.h"
#include "system_service.h"
#include "wifi_init.h"
#include "net_platform_services.h"
#include "wifi_service.h"
#include "zigbee_service.h"
#include "ws_manager.h"
#include "web_server.h"
#include "cJSON.h"
#include <stdio.h>
#include <inttypes.h>
#include <string.h>
#include <unistd.h>
#include "lwip/sockets.h"
#include "lwip/inet.h"

static device_service_handle_t s_device_service = NULL;
static gateway_state_handle_t s_gateway_state = NULL;
static zigbee_service_handle_t s_zigbee_service = NULL;
static wifi_service_handle_t s_wifi_service = NULL;
static system_service_handle_t s_system_service = NULL;
static gateway_wifi_system_handle_t s_wifi_system = NULL;
static gateway_jobs_handle_t s_jobs = NULL;
static api_usecases_handle_t s_api_usecases = NULL;
static wifi_runtime_ctx_t s_wifi_runtime = {0};
static bool s_runtime_bound = false;

static gateway_status_t web_selftest_device_repo_load(void *ctx,
                                                      gateway_device_record_t *devices,
                                                      size_t max_devices,
                                                      int *device_count,
                                                      bool *loaded)
{
    (void)ctx;
    return gateway_persistence_devices_load(devices, max_devices, device_count, loaded);
}

static gateway_status_t web_selftest_device_repo_save(void *ctx,
                                                      const gateway_device_record_t *devices,
                                                      size_t max_devices,
                                                      int device_count)
{
    (void)ctx;
    return gateway_persistence_devices_save(devices, max_devices, device_count);
}

static const device_service_repo_port_t s_web_selftest_device_repo_port = {
    .load = web_selftest_device_repo_load,
    .save = web_selftest_device_repo_save,
    .ctx = NULL,
};

static gateway_status_t web_selftest_lock_create(void *ctx, void **out_lock)
{
    (void)ctx;
    static int s_lock_dummy = 0;
    if (!out_lock) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    *out_lock = &s_lock_dummy;
    return GATEWAY_STATUS_OK;
}

static void web_selftest_lock_destroy(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static void web_selftest_lock_enter(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static void web_selftest_lock_exit(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static const device_service_lock_port_t s_web_selftest_lock_port = {
    .create = web_selftest_lock_create,
    .destroy = web_selftest_lock_destroy,
    .enter = web_selftest_lock_enter,
    .exit = web_selftest_lock_exit,
    .ctx = NULL,
};

static void ensure_stateful_handles(void)
{
    if (!s_device_service) {
        device_service_init_params_t params = {
            .lock_port = &s_web_selftest_lock_port,
            .repo_port = &s_web_selftest_device_repo_port,
            .notifier = NULL,
        };
        TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, device_service_create_with_params(&params, &s_device_service));
    }
    if (!s_gateway_state) {
        TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, gateway_state_create(&s_gateway_state));
    }

    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, device_service_init(s_device_service));
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, gateway_state_init(s_gateway_state));

        if (!s_runtime_bound) {
            TEST_ASSERT_EQUAL(ESP_OK, wifi_service_create(&s_wifi_service));
            TEST_ASSERT_EQUAL(ESP_OK, system_service_create(&s_system_service));
            gateway_wifi_system_init_params_t wifi_system_params = {
                .gateway_state_handle = s_gateway_state,
                .wifi_service_handle = s_wifi_service,
                .system_service_handle = s_system_service,
            };
            zigbee_service_init_params_t zigbee_service_params = {
                .device_service = s_device_service,
                .gateway_state = s_gateway_state,
                .runtime_ops = NULL,
            };
            gateway_jobs_init_params_t jobs_params = {
                .wifi_service_handle = s_wifi_service,
                .system_service_handle = s_system_service,
            };

        TEST_ASSERT_EQUAL(ESP_OK, zigbee_service_create(&zigbee_service_params, &s_zigbee_service));
        TEST_ASSERT_EQUAL(ESP_OK, gateway_wifi_system_create(&wifi_system_params, &s_wifi_system));
        TEST_ASSERT_EQUAL(ESP_OK, gateway_jobs_create(&jobs_params, &s_jobs));
        TEST_ASSERT_EQUAL(ESP_OK, gateway_jobs_set_zigbee_service(s_jobs, s_zigbee_service));
        net_platform_services_init(s_wifi_service, s_system_service);
        if (!s_api_usecases) {
            api_usecases_init_params_t params = {
                .service_ops = NULL,
                .zigbee_service = s_zigbee_service,
                .wifi_system = s_wifi_system,
                .jobs = s_jobs,
                .ws_client_count_provider = NULL,
                .ws_metrics_provider = NULL,
                .ws_provider_ctx = NULL,
            };
            TEST_ASSERT_EQUAL(ESP_OK, api_usecases_create(&params, &s_api_usecases));
        } else {
            api_usecases_set_runtime_handles(s_api_usecases, s_zigbee_service, s_wifi_system, s_jobs);
        }
        api_usecases_set_service_ops_with_handle(s_api_usecases, NULL);
        TEST_ASSERT_EQUAL(ESP_OK, wifi_init_bind_state(&s_wifi_runtime, s_gateway_state, s_wifi_service, s_system_service));
        s_runtime_bound = true;
    }
}

static void test_reset_devices(void)
{
    ensure_stateful_handles();
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, device_service_init(s_device_service));

    zb_device_t snapshot[MAX_DEVICES] = {0};
    int count = device_service_get_snapshot(s_device_service, snapshot, MAX_DEVICES);
    for (int i = 0; i < count; i++) {
        device_service_delete(s_device_service, snapshot[i].short_addr);
    }
}

static void test_seed_devices(const zb_device_t *devices, int count, bool reset_first)
{
    TEST_ASSERT_NOT_NULL(devices);
    TEST_ASSERT_TRUE(count >= 0);
    TEST_ASSERT_TRUE(count <= MAX_DEVICES);
    ensure_stateful_handles();
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, device_service_init(s_device_service));
    if (reset_first) {
        test_reset_devices();
    }

    for (int i = 0; i < count; i++) {
        gateway_ieee_addr_t ieee = {0};
        ieee[0] = (uint8_t)(devices[i].short_addr & 0xFF);
        ieee[1] = (uint8_t)((devices[i].short_addr >> 8) & 0xFF);
        device_service_add_with_ieee(s_device_service, devices[i].short_addr, ieee);
        device_service_update_name(s_device_service, devices[i].short_addr, devices[i].name);
    }
}

static void test_devices_json_builder_small_buffer_fails(void)
{
    ensure_stateful_handles();
    char buf[16];
    size_t out_len = 0;
    esp_err_t ret = build_devices_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, ret);
}

static void test_status_json_builder_small_buffer_fails(void)
{
    ensure_stateful_handles();
    char buf[24];
    size_t out_len = 0;
    esp_err_t ret = build_status_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, ret);
}

static void test_devices_json_builder_ok(void)
{
    ensure_stateful_handles();
    char buf[1024];
    size_t out_len = 0;
    esp_err_t ret = build_devices_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_OK, ret);
    TEST_ASSERT_GREATER_THAN_UINT32(0, (uint32_t)out_len);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"devices\""));
}

static void test_status_json_builder_ok(void)
{
    ensure_stateful_handles();
    char buf[1536];
    size_t out_len = 0;
    esp_err_t ret = build_status_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_OK, ret);
    TEST_ASSERT_GREATER_THAN_UINT32(0, (uint32_t)out_len);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"pan_id\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"channel\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"short_addr\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"devices\""));
}

static void test_health_json_builder_with_large_error_ring_truncates_and_stays_valid(void)
{
    ensure_stateful_handles();
    for (int i = 0; i < 10; i++) {
        char msg[48];
        snprintf(msg, sizeof(msg), "selftest error %d", i);
        gateway_error_ring_add("api", -100 - i, msg);
    }

    char buf[4096];
    size_t out_len = 0;
    esp_err_t ret = build_health_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_OK, ret);
    TEST_ASSERT_GREATER_THAN_UINT32(0, (uint32_t)out_len);

    cJSON *root = cJSON_ParseWithLength(buf, out_len);
    TEST_ASSERT_NOT_NULL(root);

    cJSON *errors = cJSON_GetObjectItem(root, "errors");
    TEST_ASSERT_TRUE(cJSON_IsArray(errors));
    TEST_ASSERT_TRUE(cJSON_GetArraySize(errors) <= 5);

    cJSON *system = cJSON_GetObjectItem(root, "system");
    TEST_ASSERT_TRUE(cJSON_IsObject(system));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(system, "uptime_ms")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(system, "heap_free")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(system, "heap_min")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(system, "heap_largest_block")));

    cJSON_Delete(root);
}

static cJSON *find_neighbor_by_addr(cJSON *neighbors, uint16_t short_addr)
{
    if (!cJSON_IsArray(neighbors)) {
        return NULL;
    }
    const int n = cJSON_GetArraySize(neighbors);
    for (int i = 0; i < n; i++) {
        cJSON *item = cJSON_GetArrayItem(neighbors, i);
        cJSON *addr = cJSON_GetObjectItem(item, "short_addr");
        if (cJSON_IsNumber(addr) && (uint16_t)addr->valueint == short_addr) {
            return item;
        }
    }
    return NULL;
}

static void test_lqi_json_mapper_uses_cached_snapshot_contract(void)
{
    zb_device_t devices[2] = {
        {.short_addr = 0x1001, .name = "Dev A"},
        {.short_addr = 0x1002, .name = "Dev B"},
    };
    ensure_stateful_handles();
    test_seed_devices(devices, 2, true);
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK,
                      gateway_state_update_lqi(s_gateway_state, 0x1001, 150, 127, GATEWAY_LQI_SOURCE_MGMT_LQI, 1000));
    TEST_ASSERT_EQUAL(
        GATEWAY_STATUS_OK,
        gateway_state_update_lqi(s_gateway_state, 0x1002, 70, -80, GATEWAY_LQI_SOURCE_NEIGHBOR_TABLE, 900));

    char buf[2048];
    size_t out_len = 0;
    esp_err_t ret = build_lqi_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_OK, ret);
    TEST_ASSERT_GREATER_THAN_UINT32(0, (uint32_t)out_len);

    cJSON *root = cJSON_ParseWithLength(buf, out_len);
    TEST_ASSERT_NOT_NULL(root);

    cJSON *neighbors = cJSON_GetObjectItem(root, "neighbors");
    TEST_ASSERT_TRUE(cJSON_IsArray(neighbors));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(neighbors));

    cJSON *a = find_neighbor_by_addr(neighbors, 0x1001);
    cJSON *b = find_neighbor_by_addr(neighbors, 0x1002);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);

    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(a, "lqi")));
    TEST_ASSERT_EQUAL_INT(150, cJSON_GetObjectItem(a, "lqi")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(a, "rssi")));
    TEST_ASSERT_EQUAL_STRING("warn", cJSON_GetObjectItem(a, "quality")->valuestring);
    TEST_ASSERT_EQUAL_STRING("mgmt_lqi", cJSON_GetObjectItem(a, "source")->valuestring);

    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(b, "lqi")));
    TEST_ASSERT_EQUAL_INT(70, cJSON_GetObjectItem(b, "lqi")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(b, "rssi")));
    TEST_ASSERT_EQUAL_INT(-80, cJSON_GetObjectItem(b, "rssi")->valueint);
    TEST_ASSERT_EQUAL_STRING("bad", cJSON_GetObjectItem(b, "quality")->valuestring);
    TEST_ASSERT_EQUAL_STRING("neighbor_table", cJSON_GetObjectItem(b, "source")->valuestring);

    TEST_ASSERT_EQUAL_STRING("mgmt_lqi", cJSON_GetObjectItem(root, "source")->valuestring);
    TEST_ASSERT_EQUAL_INT(1000, cJSON_GetObjectItem(root, "updated_ms")->valueint);

    cJSON_Delete(root);
}

static void test_health_snapshot_usecase_contract(void)
{
    gateway_network_state_t net = {
        .zigbee_started = true,
        .factory_new = false,
        .pan_id = 0x1234,
        .channel = 15,
        .short_addr = 0x0000,
    };
    gateway_wifi_state_t wifi = {
        .sta_connected = true,
        .fallback_ap_active = false,
        .loaded_from_nvs = true,
        .active_ssid = "SelfTestNet",
    };
    ensure_stateful_handles();
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, gateway_state_set_network(s_gateway_state, &net));
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, gateway_state_set_wifi(s_gateway_state, &wifi));

    api_health_snapshot_t snap = {0};
    esp_err_t ret = api_usecase_collect_health_snapshot(s_api_usecases, &snap);
    TEST_ASSERT_EQUAL(ESP_OK, ret);

    TEST_ASSERT_TRUE(snap.zigbee_started);
    TEST_ASSERT_EQUAL_UINT16(0x1234, (uint16_t)snap.zigbee_pan_id);
    TEST_ASSERT_EQUAL_UINT8(15, (uint8_t)snap.zigbee_channel);
    TEST_ASSERT_TRUE(snap.wifi_sta_connected);
    TEST_ASSERT_FALSE(snap.wifi_fallback_ap_active);
    TEST_ASSERT_EQUAL_STRING("SelfTestNet", snap.wifi_active_ssid);
    TEST_ASSERT_TRUE(snap.telemetry.heap_free > 0);
}

static void test_health_json_wifi_active_ssid_is_canonical(void)
{
    ensure_stateful_handles();
    gateway_wifi_state_t saved = {.fallback_ap_active = true, .network_saved = true, .active_ssid = "SelfTestNet"};
    TEST_ASSERT_EQUAL(GATEWAY_STATUS_OK, gateway_state_set_wifi(s_gateway_state, &saved));
    char buf[4096];
    size_t out_len = 0;
    esp_err_t ret = build_health_json_compact(s_api_usecases, buf, sizeof(buf), &out_len);
    TEST_ASSERT_EQUAL(ESP_OK, ret);

    cJSON *root = cJSON_ParseWithLength(buf, out_len);
    TEST_ASSERT_NOT_NULL(root);
    cJSON *wifi = cJSON_GetObjectItem(root, "wifi");
    TEST_ASSERT_TRUE(cJSON_IsObject(wifi));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(wifi, "active_ssid")));
    TEST_ASSERT_NULL(cJSON_GetObjectItem(wifi, "ssid"));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(wifi, "fallback_ap_active")));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(wifi, "network_saved")));
    cJSON_Delete(root);
}

static void test_contract_boundaries_control(void)
{
    api_control_request_t req = {0};

    TEST_ASSERT_EQUAL(ESP_OK, api_parse_control_json("{\"addr\":1,\"ep\":1,\"cmd\":0}", &req));
    TEST_ASSERT_EQUAL(ESP_OK, api_parse_control_json("{\"addr\":65535,\"ep\":240,\"cmd\":1}", &req));
    TEST_ASSERT_EQUAL(ESP_OK, api_parse_control_json("{\"addr\":1,\"cmd\":1}", &req));
    TEST_ASSERT_EQUAL_UINT8(0, req.ep);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_control_json("{\"addr\":1,\"ep\":\"1\",\"cmd\":1}", &req));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_control_json("{\"addr\":0,\"ep\":1,\"cmd\":1}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_control_json("{\"addr\":65536,\"ep\":1,\"cmd\":1}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_control_json("{\"addr\":1,\"ep\":0,\"cmd\":1}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_control_json("{\"addr\":1,\"ep\":241,\"cmd\":1}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_control_json("{\"addr\":1,\"ep\":1,\"cmd\":2}", &req));
}

static void test_contract_boundaries_wifi_settings(void)
{
    api_wifi_save_request_t req = {0};

    TEST_ASSERT_EQUAL(ESP_OK, api_parse_wifi_save_json("{\"ssid\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"password\":\"12345678\"}", &req));
    TEST_ASSERT_EQUAL(ESP_OK, api_parse_wifi_save_json("{\"ssid\":\"S\",\"password\":\"1234567890123456789012345678901234567890123456789012345678901234\"}", &req));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_wifi_save_json("{\"ssid\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"password\":\"12345678\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_wifi_save_json("{\"ssid\":\"S\",\"password\":\"1234567\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_wifi_save_json("{\"ssid\":\"S\",\"password\":\"12345678901234567890123456789012345678901234567890123456789012345\"}", &req));
}

static void test_contract_boundaries_mqtt_settings(void)
{
    static api_mqtt_save_request_t req;

    TEST_ASSERT_EQUAL(ESP_OK, api_parse_mqtt_save_json("{\"enabled\":true,\"host\":\"10.0.0.2\",\"port\":65535,\"username\":\"u\",\"password\":\"a\\\"b\"}", &req));
    TEST_ASSERT_TRUE(req.settings.enabled && !req.keep_password && req.settings.port == 65535);
    TEST_ASSERT_EQUAL_STRING("a\"b", req.settings.password);
    TEST_ASSERT_EQUAL(ESP_OK, api_parse_mqtt_save_json("{\"enabled\":false,\"host\":\"\",\"port\":1,\"username\":\"\"}", &req));
    TEST_ASSERT_TRUE(!req.settings.enabled && req.keep_password && req.settings.password[0] == '\0');

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_mqtt_save_json("{\"enabled\":1,\"host\":\"h\",\"port\":1883,\"username\":\"\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_mqtt_save_json("{\"enabled\":true,\"host\":\"h\",\"port\":0,\"username\":\"\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_mqtt_save_json("{\"enabled\":true,\"host\":\"h\",\"port\":65536,\"username\":\"\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_mqtt_save_json("{\"enabled\":true,\"host\":\"h\",\"port\":1883}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_mqtt_save_json("{\"enabled\":true,\"host\":\"h\",\"port\":1883,\"username\":\"\",\"password\":null}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_mqtt_save_json("{\"enabled\":true,\"host\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"port\":1883,\"username\":\"\"}", &req));
}

static void test_contract_boundaries_rename(void)
{
    api_rename_request_t req = {0};

    TEST_ASSERT_EQUAL(ESP_OK, api_parse_rename_json("{\"short_addr\":1,\"name\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\"}", &req));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_rename_json("{\"short_addr\":0,\"name\":\"Lamp\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_rename_json("{\"short_addr\":1,\"name\":\"\"}", &req));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, api_parse_rename_json("{\"short_addr\":1,\"name\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\"}", &req));
}

static void test_factory_reset_report_smoke(void)
{
    ensure_stateful_handles();
    api_factory_reset_report_t report = {0};
    TEST_ASSERT_EQUAL(ESP_OK, api_usecase_get_factory_reset_report(s_api_usecases, &report));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, report.wifi_err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, report.devices_err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, report.zigbee_storage_err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, report.zigbee_fct_err);
}

static void test_frontend_contract_status_envelope_smoke(void)
{
    const char *json = "{\"status\":\"ok\",\"data\":{\"pan_id\":4660,\"channel\":13,\"short_addr\":0,\"devices\":[]}}";
    cJSON *root = cJSON_Parse(json);
    TEST_ASSERT_NOT_NULL(root);

    cJSON *status = cJSON_GetObjectItem(root, "status");
    cJSON *data = cJSON_GetObjectItem(root, "data");
    TEST_ASSERT_TRUE(cJSON_IsString(status));
    TEST_ASSERT_EQUAL_STRING("ok", status->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsObject(data));
    TEST_ASSERT_TRUE(cJSON_IsArray(cJSON_GetObjectItem(data, "devices")));

    cJSON_Delete(root);
}

static void test_frontend_contract_scan_envelope_smoke(void)
{
    const char *json = "{\"status\":\"ok\",\"data\":[{\"ssid\":\"Net\",\"rssi\":-42,\"auth\":3}]}";
    cJSON *root = cJSON_Parse(json);
    TEST_ASSERT_NOT_NULL(root);

    cJSON *data = cJSON_GetObjectItem(root, "data");
    TEST_ASSERT_TRUE(cJSON_IsArray(data));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(data));

    cJSON_Delete(root);
}

static void test_frontend_contract_factory_reset_envelope_smoke(void)
{
    const char *json = "{\"status\":\"ok\",\"data\":{\"message\":\"Factory reset done. Rebooting...\",\"details\":{\"wifi\":\"ESP_OK\",\"devices\":\"ESP_OK\",\"zigbee_storage\":\"ESP_OK\",\"zigbee_fct\":\"ESP_OK\"}}}";
    cJSON *root = cJSON_Parse(json);
    TEST_ASSERT_NOT_NULL(root);

    cJSON *data = cJSON_GetObjectItem(root, "data");
    cJSON *details = cJSON_GetObjectItem(data, "details");
    TEST_ASSERT_TRUE(cJSON_IsObject(data));
    TEST_ASSERT_TRUE(cJSON_IsObject(details));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(details, "wifi")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(details, "devices")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(details, "zigbee_storage")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(details, "zigbee_fct")));

    cJSON_Delete(root);
}

static void test_ws_lqi_update_envelope_smoke(void)
{
    const char *json =
        "{\"version\":1,\"seq\":42,\"ts\":1700000000,\"type\":\"lqi_update\","
        "\"data\":{\"neighbors\":[{\"short_addr\":4097,\"name\":\"Dev A\",\"lqi\":150,\"rssi\":null,"
        "\"quality\":\"warn\",\"direct\":true,\"source\":\"mgmt_lqi\",\"updated_ms\":1000}],"
        "\"updated_ms\":1000,\"source\":\"mgmt_lqi\"}}";

    cJSON *root = cJSON_Parse(json);
    TEST_ASSERT_NOT_NULL(root);

    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(root, "version")));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItem(root, "version")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(root, "seq")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(root, "ts")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(root, "type")));
    TEST_ASSERT_EQUAL_STRING("lqi_update", cJSON_GetObjectItem(root, "type")->valuestring);

    cJSON *data = cJSON_GetObjectItem(root, "data");
    TEST_ASSERT_TRUE(cJSON_IsObject(data));
    cJSON *neighbors = cJSON_GetObjectItem(data, "neighbors");
    TEST_ASSERT_TRUE(cJSON_IsArray(neighbors));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(neighbors));

    cJSON *n0 = cJSON_GetArrayItem(neighbors, 0);
    TEST_ASSERT_TRUE(cJSON_IsObject(n0));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(n0, "short_addr")));
    TEST_ASSERT_TRUE(cJSON_IsNumber(cJSON_GetObjectItem(n0, "lqi")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(n0, "quality")));
    TEST_ASSERT_TRUE(cJSON_IsBool(cJSON_GetObjectItem(n0, "direct")));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(n0, "source")));

    cJSON_Delete(root);
}

#if CONFIG_GATEWAY_SELF_TEST_APP
static ws_manager_handle_t s_ws_manager_handle = NULL;
static int s_ws_test_active_fd = 0;
static int s_ws_test_send_calls = 0;
static int s_ws_test_fail_fd = -1;
static int s_ws_test_close_calls = 0;
static bool s_ws_test_stress_mode = false;
static int s_ws_stress_send_calls = 0;
static int s_ws_stress_send_fd_301 = 0;
static int s_ws_stress_send_fd_302 = 0;
static int s_ws_stress_send_fd_303 = 0;

static ws_manager_handle_t ws_test_create_manager(void)
{
    ensure_stateful_handles();
    TEST_ASSERT_EQUAL(ESP_OK, ws_manager_create(&s_ws_manager_handle));
    TEST_ASSERT_NOT_NULL(s_ws_manager_handle);
    ws_manager_init_with_handle(s_ws_manager_handle, (httpd_handle_t)0x1, s_api_usecases);
    return s_ws_manager_handle;
}

static void ws_test_destroy_manager(void)
{
    if (s_ws_manager_handle) {
        ws_manager_destroy(s_ws_manager_handle);
        s_ws_manager_handle = NULL;
    }
}

static void ws_seed_large_device_snapshot(uint32_t iter)
{
    zb_device_t devices[MAX_DEVICES];
    int count = (MAX_DEVICES > 10) ? 10 : MAX_DEVICES;
    memset(devices, 0, sizeof(devices));
    for (int i = 0; i < count; i++) {
        devices[i].short_addr = (uint16_t)(0x2000 + i);
        snprintf(devices[i].name, sizeof(devices[i].name), "BackpressureNode-%02d-%04" PRIu32, i, iter);
    }
    test_seed_devices(devices, count, true);
}

static esp_err_t ws_test_send_frame_async(httpd_handle_t hd, int fd, httpd_ws_frame_t *frame)
{
    (void)hd;
    (void)frame;
    if (s_ws_test_stress_mode) {
        s_ws_stress_send_calls++;
        if (fd == 301) {
            s_ws_stress_send_fd_301++;
            return ESP_OK;
        }
        if (fd == 302) {
            s_ws_stress_send_fd_302++;
            if (s_ws_stress_send_fd_302 > 8) {
                return ESP_ERR_NO_MEM;
            }
            return ESP_OK;
        }
        if (fd == 303) {
            s_ws_stress_send_fd_303++;
            if (s_ws_stress_send_fd_303 > 16) {
                return ESP_ERR_TIMEOUT;
            }
            return ESP_OK;
        }
        return ESP_OK;
    }
    s_ws_test_send_calls++;
    if (fd == s_ws_test_fail_fd) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static int ws_test_req_to_sockfd(httpd_req_t *req)
{
    (void)req;
    return s_ws_test_active_fd;
}

static esp_err_t ws_test_recv_frame(httpd_req_t *req, httpd_ws_frame_t *pkt, size_t max_len)
{
    (void)req;
    (void)max_len;
    pkt->type = HTTPD_WS_TYPE_TEXT;
    return ESP_OK;
}

static esp_err_t ws_test_resp_set_status(httpd_req_t *req, const char *status)
{
    (void)req;
    (void)status;
    return ESP_OK;
}

static esp_err_t ws_test_resp_send(httpd_req_t *req, const char *buf, ssize_t buf_len)
{
    (void)req;
    (void)buf;
    (void)buf_len;
    return ESP_OK;
}

static int ws_test_close_socket(int fd)
{
    (void)fd;
    s_ws_test_close_calls++;
    return 0;
}

static void test_ws_runtime_socket_lifecycle_disconnect_reconnect_backpressure(void)
{
    s_ws_test_active_fd = 101;
    s_ws_test_send_calls = 0;
    s_ws_test_fail_fd = -1;
    s_ws_test_close_calls = 0;

    ws_manager_transport_ops_t ops = {
        .send_frame_async = ws_test_send_frame_async,
        .req_to_sockfd = ws_test_req_to_sockfd,
        .ws_recv_frame = ws_test_recv_frame,
        .resp_set_status = ws_test_resp_set_status,
        .resp_send = ws_test_resp_send,
        .close_socket = ws_test_close_socket,
    };
    ws_manager_handle_t ws = ws_test_create_manager();
    ws_manager_set_transport_ops_for_test_with_handle(ws, &ops);

    httpd_req_t req = {0};
    req.method = HTTP_GET;
    TEST_ASSERT_EQUAL(ESP_OK, ws_handler_with_handle(ws, &req));
    TEST_ASSERT_EQUAL_INT(1, ws_manager_get_client_count_with_handle(ws));

    usleep(280000);
    s_ws_test_fail_fd = s_ws_test_active_fd;
    ws_broadcast_status_with_handle(ws);
    TEST_ASSERT_EQUAL_INT(0, ws_manager_get_client_count_with_handle(ws));
    TEST_ASSERT_GREATER_THAN_INT(0, s_ws_test_send_calls);

    s_ws_test_active_fd = 202;
    s_ws_test_fail_fd = -1;
    TEST_ASSERT_EQUAL(ESP_OK, ws_handler_with_handle(ws, &req));
    TEST_ASSERT_EQUAL_INT(1, ws_manager_get_client_count_with_handle(ws));

    ws_httpd_close_fn_with_handle(ws, NULL, s_ws_test_active_fd);
    TEST_ASSERT_EQUAL_INT(0, ws_manager_get_client_count_with_handle(ws));
    TEST_ASSERT_EQUAL_INT(1, s_ws_test_close_calls);

    ws_manager_reset_transport_ops_for_test_with_handle(ws);
    ws_test_destroy_manager();
}

static void test_ws_runtime_backpressure_stress_prunes_clients_and_stays_responsive(void)
{
    s_ws_test_stress_mode = true;
    s_ws_stress_send_calls = 0;
    s_ws_stress_send_fd_301 = 0;
    s_ws_stress_send_fd_302 = 0;
    s_ws_stress_send_fd_303 = 0;

    ws_manager_transport_ops_t ops = {
        .send_frame_async = ws_test_send_frame_async,
        .req_to_sockfd = ws_test_req_to_sockfd,
        .ws_recv_frame = ws_test_recv_frame,
        .resp_set_status = ws_test_resp_set_status,
        .resp_send = ws_test_resp_send,
        .close_socket = ws_test_close_socket,
    };
    ws_manager_handle_t ws = ws_test_create_manager();
    ws_manager_set_transport_ops_for_test_with_handle(ws, &ops);

    httpd_req_t req = {0};
    req.method = HTTP_GET;

    s_ws_test_active_fd = 301;
    TEST_ASSERT_EQUAL(ESP_OK, ws_handler_with_handle(ws, &req));
    s_ws_test_active_fd = 302;
    TEST_ASSERT_EQUAL(ESP_OK, ws_handler_with_handle(ws, &req));
    s_ws_test_active_fd = 303;
    TEST_ASSERT_EQUAL(ESP_OK, ws_handler_with_handle(ws, &req));
    TEST_ASSERT_EQUAL_INT(3, ws_manager_get_client_count_with_handle(ws));

    for (int i = 0; i < 28; i++) {
        ws_seed_large_device_snapshot((uint32_t)i);
        ws_broadcast_status_with_handle(ws);
        usleep(130000);
    }

    TEST_ASSERT_GREATER_THAN_INT(20, s_ws_stress_send_calls);
    TEST_ASSERT_GREATER_THAN_INT(8, s_ws_stress_send_fd_302);
    TEST_ASSERT_GREATER_THAN_INT(16, s_ws_stress_send_fd_303);
    TEST_ASSERT_EQUAL_INT(1, ws_manager_get_client_count_with_handle(ws));

    s_ws_test_stress_mode = false;
    ws_manager_reset_transport_ops_for_test_with_handle(ws);
    ws_test_destroy_manager();
}
#endif

#if CONFIG_GATEWAY_SELF_TEST_APP
static int ws_connect_localhost(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0) {
        return -1;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }

    struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

static bool ws_send_handshake_and_wait_101(int fd)
{
    const char *req =
        "GET /ws HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGVzdF93c19rZXlfMTIzNDU2Nw==\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "\r\n";
    if (send(fd, req, strlen(req), 0) < 0) {
        return false;
    }

    char resp[512];
    int n = recv(fd, resp, sizeof(resp) - 1, 0);
    if (n <= 0) {
        return false;
    }
    resp[n] = '\0';
    return strstr(resp, "101 Switching Protocols") != NULL;
}

static bool ws_send_client_close_frame(int fd)
{
    // RFC6455 compliant client close frame: masked payload with status code 1000.
    const uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
    const uint8_t payload[2] = {0x03, 0xE8};
    const uint8_t close_frame[8] = {
        0x88,                               // FIN + CLOSE opcode
        0x82,                               // MASK + payload len 2
        mask[0], mask[1], mask[2], mask[3],
        (uint8_t)(payload[0] ^ mask[0]),   // masked status code bytes
        (uint8_t)(payload[1] ^ mask[1]),
    };
    return send(fd, close_frame, sizeof(close_frame), 0) == (int)sizeof(close_frame);
}

static void test_ws_runtime_socket_lifecycle_real_stack_disconnect_reconnect_backpressure(void)
{
    ensure_stateful_handles();
    ws_manager_handle_t ws_server_manager = NULL;
    TEST_ASSERT_EQUAL(ESP_OK, ws_manager_create(&ws_server_manager));
    TEST_ASSERT_NOT_NULL(ws_server_manager);
    stop_web_server(ws_server_manager);
    start_web_server(ws_server_manager, s_api_usecases);
    usleep(120000);

    int fd1 = ws_connect_localhost();
    TEST_ASSERT_TRUE(fd1 >= 0);
    TEST_ASSERT_TRUE(ws_send_handshake_and_wait_101(fd1));
    usleep(120000);
    TEST_ASSERT_EQUAL_INT(1, web_server_get_ws_client_count(ws_server_manager));

    TEST_ASSERT_TRUE(ws_send_client_close_frame(fd1));
    usleep(120000);
    close(fd1);
    usleep(120000);
    TEST_ASSERT_EQUAL_INT(0, web_server_get_ws_client_count(ws_server_manager));

    int fd2 = ws_connect_localhost();
    TEST_ASSERT_TRUE(fd2 >= 0);
    TEST_ASSERT_TRUE(ws_send_handshake_and_wait_101(fd2));
    usleep(120000);
    TEST_ASSERT_EQUAL_INT(1, web_server_get_ws_client_count(ws_server_manager));

    // Abrupt disconnect (no WS close) + broadcast => send failure path should prune client.
    close(fd2);
    usleep(120000);
    web_server_broadcast_ws_status(ws_server_manager);
    usleep(120000);
    TEST_ASSERT_EQUAL_INT(0, web_server_get_ws_client_count(ws_server_manager));

    int fd3 = ws_connect_localhost();
    TEST_ASSERT_TRUE(fd3 >= 0);
    TEST_ASSERT_TRUE(ws_send_handshake_and_wait_101(fd3));
    usleep(120000);
    TEST_ASSERT_EQUAL_INT(1, web_server_get_ws_client_count(ws_server_manager));
    close(fd3);
    usleep(120000);

    stop_web_server(ws_server_manager);
    ws_manager_destroy(ws_server_manager);
}
#endif

void gateway_web_register_self_tests(void)
{
    RUN_TEST(test_devices_json_builder_small_buffer_fails);
    RUN_TEST(test_status_json_builder_small_buffer_fails);
    RUN_TEST(test_devices_json_builder_ok);
    RUN_TEST(test_status_json_builder_ok);
    RUN_TEST(test_health_json_builder_with_large_error_ring_truncates_and_stays_valid);
    RUN_TEST(test_lqi_json_mapper_uses_cached_snapshot_contract);
    RUN_TEST(test_health_snapshot_usecase_contract);
    RUN_TEST(test_health_json_wifi_active_ssid_is_canonical);
    RUN_TEST(test_contract_boundaries_control);
    RUN_TEST(test_contract_boundaries_wifi_settings);
    RUN_TEST(test_contract_boundaries_mqtt_settings);
    RUN_TEST(test_contract_boundaries_rename);
    RUN_TEST(test_factory_reset_report_smoke);
    RUN_TEST(test_frontend_contract_status_envelope_smoke);
    RUN_TEST(test_frontend_contract_scan_envelope_smoke);
    RUN_TEST(test_frontend_contract_factory_reset_envelope_smoke);
    RUN_TEST(test_ws_lqi_update_envelope_smoke);
#if CONFIG_GATEWAY_SELF_TEST_APP
    RUN_TEST(test_ws_runtime_socket_lifecycle_disconnect_reconnect_backpressure);
    RUN_TEST(test_ws_runtime_backpressure_stress_prunes_clients_and_stays_responsive);
    RUN_TEST(test_ws_runtime_socket_lifecycle_real_stack_disconnect_reconnect_backpressure);
#endif
}
