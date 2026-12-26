#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "gateway_update_rules.h"

#define STEP_MS 10000

static void test_working_firmware_is_kept_after_the_stable_time(void)
{
    gateway_update_rules_t rules = {0};
    assert(gateway_update_rules_step(&rules, 10000, false) == GATEWAY_UPDATE_WAIT);
    for (int64_t t = 20000; t < 20000 + GATEWAY_UPDATE_STABLE_MS; t += STEP_MS) {
        assert(gateway_update_rules_step(&rules, t, true) == GATEWAY_UPDATE_WAIT);
    }
    assert(gateway_update_rules_step(&rules, 20000 + GATEWAY_UPDATE_STABLE_MS, true) == GATEWAY_UPDATE_KEEP);
}

static void test_a_break_restarts_the_stable_time(void)
{
    gateway_update_rules_t rules = {0};
    assert(gateway_update_rules_step(&rules, 10000, true) == GATEWAY_UPDATE_WAIT);
    assert(gateway_update_rules_step(&rules, 60000, false) == GATEWAY_UPDATE_WAIT);
    assert(gateway_update_rules_step(&rules, 70000, true) == GATEWAY_UPDATE_WAIT);
    assert(gateway_update_rules_step(&rules, 69999 + GATEWAY_UPDATE_STABLE_MS, true) == GATEWAY_UPDATE_WAIT);
    assert(gateway_update_rules_step(&rules, 70000 + GATEWAY_UPDATE_STABLE_MS, true) == GATEWAY_UPDATE_KEEP);
}

static void test_firmware_that_never_works_is_given_up_at_the_deadline(void)
{
    gateway_update_rules_t rules = {0};
    for (int64_t t = STEP_MS; t < GATEWAY_UPDATE_DEADLINE_MS; t += STEP_MS) {
        assert(gateway_update_rules_step(&rules, t, false) == GATEWAY_UPDATE_WAIT);
    }
    assert(gateway_update_rules_step(&rules, GATEWAY_UPDATE_DEADLINE_MS, false) == GATEWAY_UPDATE_ROLL_BACK);
}

static void test_firmware_working_at_the_deadline_may_finish(void)
{
    const int64_t start = GATEWAY_UPDATE_DEADLINE_MS - STEP_MS;
    gateway_update_rules_t rules = {0};
    assert(gateway_update_rules_step(&rules, start, true) == GATEWAY_UPDATE_WAIT);
    assert(gateway_update_rules_step(&rules, start + 2 * STEP_MS, true) == GATEWAY_UPDATE_WAIT);
    gateway_update_rules_t broken = rules;
    assert(gateway_update_rules_step(&broken, start + 3 * STEP_MS, false) == GATEWAY_UPDATE_ROLL_BACK);
    assert(gateway_update_rules_step(&rules, start + GATEWAY_UPDATE_STABLE_MS, true) == GATEWAY_UPDATE_KEEP);
}

int main(void)
{
    test_working_firmware_is_kept_after_the_stable_time();
    test_a_break_restarts_the_stable_time();
    test_firmware_that_never_works_is_given_up_at_the_deadline();
    test_firmware_working_at_the_deadline_may_finish();
    printf("Host tests passed: update_rules_host_test\n");
    return 0;
}
