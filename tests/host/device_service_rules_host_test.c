#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "device_service_rules.h"

static void set_ieee(gateway_ieee_addr_t out, uint8_t seed)
{
    for (size_t i = 0; i < sizeof(gateway_ieee_addr_t); i++) {
        out[i] = (uint8_t)(seed + i);
    }
}

static void test_upsert_add_and_update(void)
{
    gateway_device_record_t devices[2] = {0};
    int count = 0;
    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    set_ieee(ieee_a, 0x10);
    set_ieee(ieee_b, 0x20);

    device_service_rules_result_t add_result = device_service_rules_upsert(
        devices, &count, 2, 0x1234, ieee_a, "Device");
    assert(add_result == DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(count == 1);
    assert(devices[0].short_addr == 0x1234);
    assert(memcmp(devices[0].ieee_addr, ieee_a, sizeof(gateway_ieee_addr_t)) == 0);
    assert(strcmp(devices[0].name, "Device 0x1234") == 0);

    device_service_rules_result_t update_result = device_service_rules_upsert(
        devices, &count, 2, 0x1234, ieee_b, "Device");
    assert(update_result == DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(count == 1);
    assert(memcmp(devices[0].ieee_addr, ieee_b, sizeof(gateway_ieee_addr_t)) == 0);
    assert(device_service_rules_upsert(devices, &count, 2, 0x1234, ieee_b, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_NO_CHANGE);
}

static void test_rejoin_with_new_short_addr_keeps_record(void)
{
    gateway_device_record_t devices[2] = {0};
    int count = 0;
    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    set_ieee(ieee_a, 0x10);
    set_ieee(ieee_b, 0x20);
    device_service_rules_upsert(devices, &count, 2, 0x0001, ieee_a, "Device");
    device_service_rules_upsert(devices, &count, 2, 0x0002, ieee_b, "Device");
    assert(device_service_rules_rename(devices, count, 0x0001, "Kitchen"));

    /* Works with a full table, keeps a user name and refreshes a default one. */
    assert(device_service_rules_upsert(devices, &count, 2, 0x0011, ieee_a, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_UPDATED);
    assert(device_service_rules_upsert(devices, &count, 2, 0x0022, ieee_b, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_UPDATED);
    assert(count == 2);
    assert(devices[0].short_addr == 0x0011);
    assert(strcmp(devices[0].name, "Kitchen") == 0);
    assert(devices[1].short_addr == 0x0022);
    assert(strcmp(devices[1].name, "Device 0x0022") == 0);
}

static void test_short_addr_taken_over_by_another_device(void)
{
    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    set_ieee(ieee_a, 0x10);
    set_ieee(ieee_b, 0x20);

    /* Unknown device: must not inherit the name, and the first device gets its name back when it returns. */
    gateway_device_record_t devices[3] = {0};
    int count = 0;
    device_service_rules_upsert(devices, &count, 3, 0x0001, ieee_a, "Device");
    assert(device_service_rules_rename(devices, count, 0x0001, "Kitchen"));
    assert(device_service_rules_upsert(devices, &count, 3, 0x0001, ieee_b, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(count == 2);
    assert(device_service_rules_find_index_by_short_addr(devices, count, 0x0001) == 1);
    assert(strcmp(devices[1].name, "Device 0x0001") == 0);
    assert(devices[0].short_addr == GATEWAY_SHORT_ADDR_NONE);
    assert(device_service_rules_find_index_by_short_addr(devices, count, GATEWAY_SHORT_ADDR_NONE) == -1);
    assert(!device_service_rules_rename(devices, count, GATEWAY_SHORT_ADDR_NONE, "Nope"));
    assert(device_service_rules_upsert(devices, &count, 3, 0x0005, ieee_a, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_UPDATED);
    assert(count == 2);
    assert(devices[0].short_addr == 0x0005);
    assert(strcmp(devices[0].name, "Kitchen") == 0);
    assert(strcmp(devices[1].name, "Device 0x0001") == 0);

    /* Known device moving to an address of an earlier and of a later record. */
    for (int pass = 0; pass < 2; pass++) {
        memset(devices, 0, sizeof(devices));
        count = 0;
        device_service_rules_upsert(devices, &count, 3, 0x0001, ieee_a, "Device");
        device_service_rules_upsert(devices, &count, 3, 0x0002, ieee_b, "Device");
        uint16_t from = pass == 0 ? 0x0002 : 0x0001;
        uint16_t to = pass == 0 ? 0x0001 : 0x0002;
        const uint8_t *mover = pass == 0 ? ieee_b : ieee_a;
        assert(device_service_rules_rename(devices, count, from, "Mover"));
        assert(device_service_rules_upsert(devices, &count, 3, to, mover, "Device") ==
               DEVICE_SERVICE_RULES_RESULT_UPDATED);
        assert(count == 1);
        assert(devices[0].short_addr == to);
        assert(memcmp(devices[0].ieee_addr, mover, sizeof(gateway_ieee_addr_t)) == 0);
        assert(strcmp(devices[0].name, "Mover") == 0);
    }

    /* The same when both have a name from the user. */
    memset(devices, 0, sizeof(devices));
    count = 0;
    device_service_rules_upsert(devices, &count, 3, 0x0001, ieee_a, "Device");
    device_service_rules_upsert(devices, &count, 3, 0x0002, ieee_b, "Device");
    assert(device_service_rules_rename(devices, count, 0x0001, "Kitchen"));
    assert(device_service_rules_rename(devices, count, 0x0002, "Hall"));
    device_service_rules_upsert(devices, &count, 3, 0x0001, ieee_b, "Device");
    device_service_rules_upsert(devices, &count, 3, 0x0002, ieee_a, "Device");
    assert(count == 2);
    assert(devices[0].short_addr == 0x0002 && strcmp(devices[0].name, "Kitchen") == 0);
    assert(devices[1].short_addr == 0x0001 && strcmp(devices[1].name, "Hall") == 0);
}

static void test_full_list_drops_a_device_without_an_address(void)
{
    gateway_device_record_t devices[2] = {0};
    int count = 0;
    gateway_ieee_addr_t ieee[4];
    for (int i = 0; i < 4; i++) {
        set_ieee(ieee[i], (uint8_t)(0x10 * (i + 1)));
    }
    device_service_rules_upsert(devices, &count, 2, 0x0001, ieee[0], "Device");
    assert(device_service_rules_rename(devices, count, 0x0001, "Kitchen"));
    device_service_rules_upsert(devices, &count, 2, 0x0001, ieee[1], "Device");
    assert(count == 2);

    assert(device_service_rules_upsert(devices, &count, 2, 0x0003, ieee[2], "Device") ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(count == 2);
    assert(devices[0].short_addr == 0x0001 && devices[1].short_addr == 0x0003);
    assert(device_service_rules_upsert(devices, &count, 2, 0x0004, ieee[3], "Device") ==
           DEVICE_SERVICE_RULES_RESULT_LIMIT_REACHED);
    assert(device_service_rules_upsert(devices, &count, 2, GATEWAY_SHORT_ADDR_NONE, ieee[0], "Device") ==
           DEVICE_SERVICE_RULES_RESULT_INVALID_ARG);
}

static void test_saved_duplicates_are_merged(void)
{
    gateway_device_record_t devices[3] = {0};
    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    set_ieee(ieee_a, 0x10);
    set_ieee(ieee_b, 0x20);
    int count = 3;
    devices[0].short_addr = 0x0001;
    memcpy(devices[0].ieee_addr, ieee_a, sizeof(ieee_a));
    strcpy(devices[0].name, "Kitchen");
    devices[1].short_addr = 0x0002;
    memcpy(devices[1].ieee_addr, ieee_b, sizeof(ieee_b));
    strcpy(devices[1].name, "Hall");
    devices[2].short_addr = 0x0003;
    memcpy(devices[2].ieee_addr, ieee_a, sizeof(ieee_a));
    strcpy(devices[2].name, "Device 0x0003");

    assert(device_service_rules_upsert(devices, &count, 3, 0x0003, ieee_a, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_UPDATED);
    assert(count == 2);
    assert(devices[0].short_addr == 0x0003);
    assert(strcmp(devices[0].name, "Kitchen") == 0);
    assert(strcmp(devices[1].name, "Hall") == 0);

    /* The user named the newer duplicate instead; with two user names the newer one wins. */
    const char *old_names[] = {"Device 0x0001", "Old name"};
    for (int pass = 0; pass < 2; pass++) {
        memset(devices, 0, sizeof(devices));
        count = 2;
        devices[0].short_addr = 0x0001;
        memcpy(devices[0].ieee_addr, ieee_a, sizeof(ieee_a));
        strcpy(devices[0].name, old_names[pass]);
        devices[1].short_addr = 0x0003;
        memcpy(devices[1].ieee_addr, ieee_a, sizeof(ieee_a));
        strcpy(devices[1].name, "Kitchen");
        assert(device_service_rules_upsert(devices, &count, 3, 0x0003, ieee_a, "Device") ==
               DEVICE_SERVICE_RULES_RESULT_UPDATED);
        assert(count == 1);
        assert(devices[0].short_addr == 0x0003);
        assert(strcmp(devices[0].name, "Kitchen") == 0);
    }
}

static void put(gateway_device_record_t *record, uint16_t short_addr, uint8_t ieee_seed, const char *name)
{
    memset(record, 0, sizeof(*record));
    record->short_addr = short_addr;
    set_ieee(record->ieee_addr, ieee_seed);
    strcpy(record->name, name);
}

static void test_merge_duplicates(void)
{
    gateway_device_record_t devices[6];
    int count = 0;
    assert(!device_service_rules_merge_duplicates(devices, &count, "Device"));

    /* Nothing to merge: also a device without an address stays as it is. */
    put(&devices[0], 0x0001, 0x10, "Kitchen");
    put(&devices[1], GATEWAY_SHORT_ADDR_NONE, 0x20, "Hall");
    count = 2;
    assert(!device_service_rules_merge_duplicates(devices, &count, "Device"));
    assert(count == 2 && devices[1].short_addr == GATEWAY_SHORT_ADDR_NONE);

    /* Three records of one device among others: the newest address and the user's name win. */
    put(&devices[0], 0x0001, 0x10, "Kitchen");
    put(&devices[1], 0x0002, 0x20, "Device 0x0002");
    put(&devices[2], 0x0003, 0x10, "Device 0x0003");
    put(&devices[3], 0x0004, 0x30, "Hall");
    put(&devices[4], 0x0005, 0x10, "Device 0x0005");
    count = 5;
    assert(device_service_rules_merge_duplicates(devices, &count, "Device"));
    assert(count == 3);
    assert(devices[0].short_addr == 0x0005 && strcmp(devices[0].name, "Kitchen") == 0);
    assert(devices[1].short_addr == 0x0002 && strcmp(devices[1].name, "Device 0x0002") == 0);
    assert(devices[2].short_addr == 0x0004 && strcmp(devices[2].name, "Hall") == 0);
    assert(!device_service_rules_merge_duplicates(devices, &count, "Device"));

    /* Records of one device next to each other. */
    for (int i = 0; i < 3; i++) {
        put(&devices[i], (uint16_t)(0x0001 + i), 0x10, i == 0 ? "Kitchen" : "Other");
    }
    count = 3;
    assert(device_service_rules_merge_duplicates(devices, &count, "Device"));
    assert(count == 1 && devices[0].short_addr == 0x0003 && strcmp(devices[0].name, "Other") == 0);

    /* Two devices with one address: the newer record has it. */
    put(&devices[0], 0x0001, 0x10, "Kitchen");
    put(&devices[1], 0x0001, 0x20, "Hall");
    count = 2;
    assert(device_service_rules_merge_duplicates(devices, &count, "Device"));
    assert(count == 2);
    assert(devices[0].short_addr == GATEWAY_SHORT_ADDR_NONE && strcmp(devices[0].name, "Kitchen") == 0);
    assert(devices[1].short_addr == 0x0001 && strcmp(devices[1].name, "Hall") == 0);

    /* Both at once. */
    put(&devices[0], 0x0001, 0x10, "Kitchen");
    put(&devices[1], 0x0002, 0x20, "Hall");
    put(&devices[2], 0x0002, 0x10, "Device 0x0002");
    put(&devices[3], 0x0001, 0x20, "Device 0x0001");
    count = 4;
    assert(device_service_rules_merge_duplicates(devices, &count, "Device"));
    assert(count == 2);
    assert(devices[0].short_addr == 0x0002 && strcmp(devices[0].name, "Kitchen") == 0);
    assert(devices[1].short_addr == 0x0001 && strcmp(devices[1].name, "Hall") == 0);
}

static void test_upsert_limit_and_fallback_prefix(void)
{
    gateway_device_record_t devices[1] = {0};
    int count = 0;
    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    set_ieee(ieee_a, 0x30);
    set_ieee(ieee_b, 0x40);

    assert(device_service_rules_upsert(devices, &count, 1, 0x0001, ieee_a, NULL) ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(strcmp(devices[0].name, "Device 0x0001") == 0);

    assert(device_service_rules_upsert(devices, &count, 1, 0x0002, ieee_b, NULL) ==
           DEVICE_SERVICE_RULES_RESULT_LIMIT_REACHED);
    assert(count == 1);
}

static void test_rename_and_find(void)
{
    gateway_device_record_t devices[2] = {0};
    int count = 0;
    gateway_ieee_addr_t ieee = {0};
    set_ieee(ieee, 0x50);

    assert(device_service_rules_upsert(devices, &count, 2, 0x1111, ieee, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(device_service_rules_find_index_by_short_addr(devices, count, 0x1111) == 0);
    assert(device_service_rules_find_index_by_short_addr(devices, count, 0x2222) == -1);

    assert(device_service_rules_rename(devices, count, 0x1111, "Kitchen Sensor"));
    assert(strcmp(devices[0].name, "Kitchen Sensor") == 0);
    assert(!device_service_rules_rename(devices, count, 0x2222, "Nope"));
}

static void test_delete_compacts_array(void)
{
    gateway_device_record_t devices[3] = {0};
    gateway_device_record_t deleted = {0};
    int count = 0;
    gateway_ieee_addr_t ieee_a = {0};
    gateway_ieee_addr_t ieee_b = {0};
    gateway_ieee_addr_t ieee_c = {0};
    set_ieee(ieee_a, 0x61);
    set_ieee(ieee_b, 0x71);
    set_ieee(ieee_c, 0x81);

    assert(device_service_rules_upsert(devices, &count, 3, 0x0101, ieee_a, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(device_service_rules_upsert(devices, &count, 3, 0x0202, ieee_b, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(device_service_rules_upsert(devices, &count, 3, 0x0303, ieee_c, "Device") ==
           DEVICE_SERVICE_RULES_RESULT_ADDED);
    assert(count == 3);

    assert(device_service_rules_delete_by_short_addr(devices, &count, 0x0202, &deleted));
    assert(count == 2);
    assert(deleted.short_addr == 0x0202);
    assert(devices[0].short_addr == 0x0101);
    assert(devices[1].short_addr == 0x0303);
    assert(!device_service_rules_delete_by_short_addr(devices, &count, 0x9999, &deleted));
}

int main(void)
{
    printf("Running host tests: device_service_rules_host_test\n");
    test_upsert_add_and_update();
    test_rejoin_with_new_short_addr_keeps_record();
    test_short_addr_taken_over_by_another_device();
    test_full_list_drops_a_device_without_an_address();
    test_saved_duplicates_are_merged();
    test_merge_duplicates();
    test_upsert_limit_and_fallback_prefix();
    test_rename_and_find();
    test_delete_compacts_array();
    printf("Host tests passed: device_service_rules_host_test\n");
    return 0;
}
