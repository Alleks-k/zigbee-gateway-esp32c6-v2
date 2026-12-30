#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "device_service.h"

typedef struct {
    gateway_status_t load_status;
    bool load_loaded;
    gateway_device_record_t load_devices[MAX_DEVICES];
    int load_count;

    gateway_status_t save_status;
    int save_calls;
} repo_stub_t;

typedef struct {
    int list_changed_calls;
    int delete_request_calls;
    uint16_t last_deleted_short_addr;
    gateway_ieee_addr_t last_deleted_ieee;
} notifier_stub_t;

static repo_stub_t g_repo;
static notifier_stub_t g_notifier;

static void reset_stubs(void)
{
    memset(&g_repo, 0, sizeof(g_repo));
    memset(&g_notifier, 0, sizeof(g_notifier));
    g_repo.load_status = GATEWAY_STATUS_OK;
    g_repo.save_status = GATEWAY_STATUS_OK;
}

static gateway_status_t lock_create(void *ctx, void **out_lock)
{
    (void)ctx;
    if (!out_lock) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    *out_lock = (void *)0x1;
    return GATEWAY_STATUS_OK;
}

static void lock_destroy(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static void lock_enter(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static void lock_exit(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static gateway_status_t repo_load(void *ctx,
                                  gateway_device_record_t *devices,
                                  size_t max_devices,
                                  int *device_count,
                                  bool *loaded)
{
    (void)ctx;
    if (!devices || !device_count || !loaded) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    if (g_repo.load_status != GATEWAY_STATUS_OK) {
        return g_repo.load_status;
    }

    *loaded = g_repo.load_loaded;
    if (!g_repo.load_loaded) {
        *device_count = 0;
        return GATEWAY_STATUS_OK;
    }

    if (g_repo.load_count < 0 || (size_t)g_repo.load_count > max_devices) {
        return GATEWAY_STATUS_INVALID_ARG;
    }
    memcpy(devices, g_repo.load_devices, sizeof(gateway_device_record_t) * (size_t)g_repo.load_count);
    *device_count = g_repo.load_count;
    return GATEWAY_STATUS_OK;
}

static gateway_status_t repo_save(void *ctx,
                                  const gateway_device_record_t *devices,
                                  size_t max_devices,
                                  int device_count)
{
    (void)ctx;
    (void)devices;
    (void)max_devices;
    (void)device_count;
    g_repo.save_calls++;
    return g_repo.save_status;
}

static void on_list_changed(void *ctx)
{
    (void)ctx;
    g_notifier.list_changed_calls++;
}

static void on_delete_request(void *ctx, uint16_t short_addr, const gateway_ieee_addr_t ieee_addr)
{
    (void)ctx;
    g_notifier.delete_request_calls++;
    g_notifier.last_deleted_short_addr = short_addr;
    memcpy(g_notifier.last_deleted_ieee, ieee_addr, sizeof(g_notifier.last_deleted_ieee));
}

static void set_ieee(gateway_ieee_addr_t out, uint8_t seed)
{
    for (size_t i = 0; i < sizeof(gateway_ieee_addr_t); i++) {
        out[i] = (uint8_t)(seed + i);
    }
}

static device_service_handle_t make_service(void)
{
    static const device_service_lock_port_t lock_port = {
        .create = lock_create,
        .destroy = lock_destroy,
        .enter = lock_enter,
        .exit = lock_exit,
        .ctx = NULL,
    };
    static const device_service_repo_port_t repo_port = {
        .load = repo_load,
        .save = repo_save,
        .ctx = NULL,
    };
    static const device_service_notifier_t notifier = {
        .on_list_changed = on_list_changed,
        .on_delete_request = on_delete_request,
        .ctx = NULL,
    };
    device_service_init_params_t params = {
        .lock_port = &lock_port,
        .repo_port = &repo_port,
        .notifier = &notifier,
    };

    device_service_handle_t handle = NULL;
    assert(device_service_create_with_params(&params, &handle) == GATEWAY_STATUS_OK);
    return handle;
}

static void test_init_propagates_load_error(void)
{
    reset_stubs();
    g_repo.load_status = GATEWAY_STATUS_FAIL;

    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_FAIL);

    gateway_device_record_t snapshot[MAX_DEVICES] = {0};
    assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 0);
    device_service_destroy(handle);
}

static void test_init_rejects_invalid_loaded_count(void)
{
    reset_stubs();
    g_repo.load_loaded = true;
    g_repo.load_count = MAX_DEVICES + 1;

    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_INVALID_ARG);

    gateway_device_record_t snapshot[MAX_DEVICES] = {0};
    assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 0);
    device_service_destroy(handle);
}

static void test_add_rolls_back_on_save_failure(void)
{
    reset_stubs();
    g_repo.save_status = GATEWAY_STATUS_FAIL;

    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x10);
    assert(device_service_add_with_ieee(handle, 0x1234, ieee) == GATEWAY_STATUS_FAIL);
    assert(g_repo.save_calls == 1);
    assert(g_notifier.list_changed_calls == 0);

    gateway_device_record_t snapshot[MAX_DEVICES] = {0};
    assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 0);
    device_service_destroy(handle);
}

static void test_update_same_name_is_noop(void)
{
    reset_stubs();

    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x20);
    assert(device_service_add_with_ieee(handle, 0x4321, ieee) == GATEWAY_STATUS_OK);
    assert(g_notifier.list_changed_calls == 1);
    assert(g_repo.save_calls == 1);

    gateway_device_record_t snapshot[MAX_DEVICES] = {0};
    int count = device_service_get_snapshot(handle, snapshot, MAX_DEVICES);
    assert(count == 1);

    g_notifier.list_changed_calls = 0;
    g_repo.save_calls = 0;
    assert(device_service_update_name(handle, 0x4321, snapshot[0].name) == GATEWAY_STATUS_OK);
    assert(g_repo.save_calls == 0);
    assert(g_notifier.list_changed_calls == 0);

    device_service_destroy(handle);
}

static void test_update_rolls_back_on_save_failure(void)
{
    reset_stubs();

    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x40);
    assert(device_service_add_with_ieee(handle, 0x2222, ieee) == GATEWAY_STATUS_OK);

    gateway_device_record_t before[MAX_DEVICES] = {0};
    int before_count = device_service_get_snapshot(handle, before, MAX_DEVICES);
    assert(before_count == 1);

    g_repo.save_status = GATEWAY_STATUS_FAIL;
    g_repo.save_calls = 0;
    g_notifier.list_changed_calls = 0;

    assert(device_service_update_name(handle, 0x2222, "NewName") == GATEWAY_STATUS_FAIL);
    assert(g_repo.save_calls == 1);
    assert(g_notifier.list_changed_calls == 0);

    gateway_device_record_t after[MAX_DEVICES] = {0};
    int after_count = device_service_get_snapshot(handle, after, MAX_DEVICES);
    assert(after_count == 1);
    assert(strcmp(after[0].name, before[0].name) == 0);

    device_service_destroy(handle);
}

static void test_delete_rolls_back_on_save_failure(void)
{
    reset_stubs();

    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x30);
    assert(device_service_add_with_ieee(handle, 0x1111, ieee) == GATEWAY_STATUS_OK);

    g_repo.save_status = GATEWAY_STATUS_FAIL;
    g_repo.save_calls = 0;
    g_notifier.list_changed_calls = 0;
    g_notifier.delete_request_calls = 0;
    assert(device_service_delete(handle, 0x1111) == GATEWAY_STATUS_FAIL);
    assert(g_repo.save_calls == 1);
    assert(g_notifier.delete_request_calls == 0);
    assert(g_notifier.list_changed_calls == 0);

    gateway_device_record_t snapshot[MAX_DEVICES] = {0};
    assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 1);

    device_service_destroy(handle);
}

static void test_on_off_state_follows_the_device(void)
{
    reset_stubs();
    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x50);
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_NOT_FOUND);
    assert(device_service_add_with_ieee(handle, 0x5555, ieee) == GATEWAY_STATUS_OK);
    assert(device_service_get_on_off(handle, 0x5555) == GATEWAY_ON_OFF_UNKNOWN);

    /* Listeners hear about changes only, and nothing is written to flash. */
    g_notifier.list_changed_calls = 0;
    g_repo.save_calls = 0;
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_UNKNOWN) == GATEWAY_STATUS_OK);
    assert(g_notifier.list_changed_calls == 0);
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_OK);
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_OK);
    assert(g_notifier.list_changed_calls == 1);
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_OFF) == GATEWAY_STATUS_OK);
    assert(g_notifier.list_changed_calls == 2);
    assert(g_repo.save_calls == 0);
    assert(device_service_get_on_off(handle, 0x5555) == GATEWAY_ON_OFF_OFF);

    /* The same device with a new short address keeps its state. */
    assert(device_service_add_with_ieee(handle, 0x6666, ieee) == GATEWAY_STATUS_OK);
    assert(device_service_get_on_off(handle, 0x5555) == GATEWAY_ON_OFF_UNKNOWN);
    assert(device_service_get_on_off(handle, 0x6666) == GATEWAY_ON_OFF_OFF);

    /* A deleted device that joins again starts as unknown. */
    assert(device_service_delete(handle, 0x6666) == GATEWAY_STATUS_OK);
    assert(device_service_add_with_ieee(handle, 0x6666, ieee) == GATEWAY_STATUS_OK);
    assert(device_service_get_on_off(handle, 0x6666) == GATEWAY_ON_OFF_UNKNOWN);

    device_service_destroy(handle);
}

static void test_level_stays_without_a_state(void)
{
    reset_stubs();
    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);
    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x40);
    assert(device_service_set_level(handle, 0x5555, 100) == GATEWAY_STATUS_NOT_FOUND);
    assert(device_service_add_with_ieee(handle, 0x5555, ieee) == GATEWAY_STATUS_OK);
    assert(device_service_get_level(handle, 0x5555) == GATEWAY_LEVEL_NONE);

    /* The brightness may be known first, and it does not change the state. */
    assert(device_service_set_level(handle, 0x5555, 100) == GATEWAY_STATUS_OK);
    assert(device_service_get_on_off(handle, 0x5555) == GATEWAY_ON_OFF_UNKNOWN);
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_OK);
    assert(device_service_get_level(handle, 0x5555) == 100);
    assert(device_service_set_on_off(handle, 0x5555, GATEWAY_ON_OFF_UNKNOWN) == GATEWAY_STATUS_OK);
    assert(device_service_get_level(handle, 0x5555) == 100);

    assert(device_service_delete(handle, 0x5555) == GATEWAY_STATUS_OK);
    assert(device_service_add_with_ieee(handle, 0x5555, ieee) == GATEWAY_STATUS_OK);
    assert(device_service_get_level(handle, 0x5555) == GATEWAY_LEVEL_NONE);
    device_service_destroy(handle);
}

static void test_on_off_state_for_a_full_list_and_replaced_devices(void)
{
    reset_stubs();
    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee = {0};
    for (int i = 0; i < MAX_DEVICES; i++) {
        set_ieee(ieee, (uint8_t)(0x10 + i));
        assert(device_service_add_with_ieee(handle, (uint16_t)(0x100 + i), ieee) == GATEWAY_STATUS_OK);
        assert(device_service_set_on_off(handle, (uint16_t)(0x100 + i), GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_OK);
    }
    for (int i = 0; i < MAX_DEVICES; i++) {
        assert(device_service_get_on_off(handle, (uint16_t)(0x100 + i)) == GATEWAY_ON_OFF_ON);
    }

    /* Another device takes over a short address: it must not inherit the state, and it can store its own. */
    set_ieee(ieee, 0xA0);
    assert(device_service_add_with_ieee(handle, 0x100, ieee) == GATEWAY_STATUS_OK);
    assert(device_service_get_on_off(handle, 0x100) == GATEWAY_ON_OFF_UNKNOWN);
    assert(device_service_set_on_off(handle, 0x100, GATEWAY_ON_OFF_OFF) == GATEWAY_STATUS_OK);
    assert(device_service_get_on_off(handle, 0x100) == GATEWAY_ON_OFF_OFF);
    assert(device_service_get_on_off(handle, 0x101) == GATEWAY_ON_OFF_ON);

    device_service_destroy(handle);
}

static void test_device_without_an_address_is_hidden_until_it_returns(void)
{
    reset_stubs();
    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);

    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    set_ieee(ieee_a, 0x10);
    set_ieee(ieee_b, 0x20);
    assert(device_service_add_with_ieee(handle, 0x0001, ieee_a) == GATEWAY_STATUS_OK);
    assert(device_service_update_name(handle, 0x0001, "Kitchen") == GATEWAY_STATUS_OK);
    assert(device_service_set_on_off(handle, 0x0001, GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_OK);
    assert(device_service_add_with_ieee(handle, 0x0001, ieee_b) == GATEWAY_STATUS_OK);

    gateway_device_record_t snapshot[MAX_DEVICES] = {0};
    assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 1);
    assert(memcmp(snapshot[0].ieee_addr, ieee_b, sizeof(ieee_b)) == 0);
    assert(device_service_delete(handle, GATEWAY_SHORT_ADDR_NONE) == GATEWAY_STATUS_NOT_FOUND);

    /* It is still saved, but its last state is not current any more. */
    gateway_on_off_state_t states[MAX_DEVICES] = {0};
    uint8_t levels[MAX_DEVICES] = {0};
    assert(device_service_set_level(handle, 0x0001, 80) == GATEWAY_STATUS_OK);
    assert(device_service_add_with_ieee(handle, 0x0001, ieee_a) == GATEWAY_STATUS_OK);
    assert(device_service_set_level(handle, 0x0001, 90) == GATEWAY_STATUS_OK);
    assert(device_service_add_with_ieee(handle, 0x0001, ieee_b) == GATEWAY_STATUS_OK);
    assert(device_service_set_on_off(handle, 0x0001, GATEWAY_ON_OFF_ON) == GATEWAY_STATUS_OK);
    assert(device_service_get_saved(handle, snapshot, states, levels, MAX_DEVICES) == 2);
    assert(snapshot[0].short_addr == GATEWAY_SHORT_ADDR_NONE && states[0] == GATEWAY_ON_OFF_UNKNOWN);
    assert(snapshot[1].short_addr == 0x0001 && states[1] == GATEWAY_ON_OFF_ON);
    /* The brightness stays: it says what kind of lamp this is. */
    assert(levels[0] == 90 && levels[1] == 80);
    assert(device_service_get_saved(handle, snapshot, states, levels, 1) == 1);

    assert(device_service_add_with_ieee(handle, 0x0002, ieee_a) == GATEWAY_STATUS_OK);
    assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 2);
    assert(snapshot[0].short_addr == 0x0002 && strcmp(snapshot[0].name, "Kitchen") == 0);
    device_service_destroy(handle);
}

static void test_saved_duplicates_are_merged_on_load(void)
{
    /* The merged list is used even if saving it fails. */
    for (int pass = 0; pass < 2; pass++) {
        reset_stubs();
        g_repo.save_status = pass == 0 ? GATEWAY_STATUS_OK : GATEWAY_STATUS_FAIL;
        g_repo.load_loaded = true;
        g_repo.load_count = 2;
        g_repo.load_devices[0].short_addr = 0x0001;
        strcpy(g_repo.load_devices[0].name, "Kitchen");
        g_repo.load_devices[1].short_addr = 0x0002;
        strcpy(g_repo.load_devices[1].name, "Пристрій 0x0002");

        device_service_handle_t handle = make_service();
        assert(device_service_init(handle) == GATEWAY_STATUS_OK);
        gateway_device_record_t snapshot[MAX_DEVICES] = {0};
        assert(device_service_get_snapshot(handle, snapshot, MAX_DEVICES) == 1);
        assert(snapshot[0].short_addr == 0x0002 && strcmp(snapshot[0].name, "Kitchen") == 0);
        assert(g_repo.save_calls == 1);
        device_service_destroy(handle);
    }

    /* A list without duplicates is not written again. */
    reset_stubs();
    g_repo.load_loaded = true;
    g_repo.load_count = 1;
    g_repo.load_devices[0].short_addr = 0x0001;
    device_service_handle_t handle = make_service();
    assert(device_service_init(handle) == GATEWAY_STATUS_OK);
    assert(g_repo.save_calls == 0);
    device_service_destroy(handle);
}

int main(void)
{
    printf("Running host tests: device_service_persistence_host_test\n");
    test_init_propagates_load_error();
    test_init_rejects_invalid_loaded_count();
    test_add_rolls_back_on_save_failure();
    test_update_same_name_is_noop();
    test_update_rolls_back_on_save_failure();
    test_delete_rolls_back_on_save_failure();
    test_on_off_state_follows_the_device();
    test_level_stays_without_a_state();
    test_on_off_state_for_a_full_list_and_replaced_devices();
    test_device_without_an_address_is_hidden_until_it_returns();
    test_saved_duplicates_are_merged_on_load();
    printf("Host tests passed: device_service_persistence_host_test\n");
    return 0;
}
