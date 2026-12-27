#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "gateway_setup_rules.h"

#define STEP_MS 100

/* Holds the button and releases it. Returns the only action seen, and when it came. */
static gateway_button_action_t press(uint32_t hold_ms, uint32_t *at_ms)
{
    uint32_t held = 0;
    gateway_button_action_t seen = GATEWAY_BUTTON_NONE;
    for (uint32_t t = STEP_MS; t <= hold_ms + 2 * STEP_MS; t += STEP_MS) {
        gateway_button_action_t action = gateway_button_step(&held, t <= hold_ms, STEP_MS);
        if (action != GATEWAY_BUTTON_NONE) {
            assert(seen == GATEWAY_BUTTON_NONE);
            seen = action;
            *at_ms = t;
        }
    }
    assert(held == 0);
    return seen;
}

static void test_button(void)
{
    uint32_t at = 0;
    assert(press(STEP_MS, &at) == GATEWAY_BUTTON_NONE);
    assert(press(GATEWAY_BUTTON_SETUP_MS - STEP_MS, &at) == GATEWAY_BUTTON_NONE);
    assert(press(GATEWAY_BUTTON_SETUP_MS, &at) == GATEWAY_BUTTON_SETUP);
    assert(at == GATEWAY_BUTTON_SETUP_MS + STEP_MS);
    assert(press(GATEWAY_BUTTON_CLEAR_PASSWORD_MS - STEP_MS, &at) == GATEWAY_BUTTON_SETUP);
    /* The password is cleared while the button is still down, and releasing it does not open setup mode too. */
    assert(press(GATEWAY_BUTTON_CLEAR_PASSWORD_MS + 50 * STEP_MS, &at) == GATEWAY_BUTTON_CLEAR_PASSWORD);
    assert(at == GATEWAY_BUTTON_CLEAR_PASSWORD_MS);
}

static void test_setup_opens_after_a_long_time_offline(void)
{
    const int64_t online = 5000000;
    assert(!gateway_setup_is_due(false, GATEWAY_SETUP_AFTER_OFFLINE_MS - 1, 0));
    assert(gateway_setup_is_due(false, GATEWAY_SETUP_AFTER_OFFLINE_MS, 0));
    assert(!gateway_setup_is_due(false, online + GATEWAY_SETUP_AFTER_OFFLINE_MS - 1, online));
    assert(gateway_setup_is_due(false, online + GATEWAY_SETUP_AFTER_OFFLINE_MS, online));
}

static void test_setup_opens_less_often_after_the_first_time(void)
{
    assert(!gateway_setup_is_due(true, GATEWAY_SETUP_AFTER_OFFLINE_MS, 0));
    assert(!gateway_setup_is_due(true, GATEWAY_SETUP_AGAIN_AFTER_OFFLINE_MS - 1, 0));
    assert(gateway_setup_is_due(true, GATEWAY_SETUP_AGAIN_AFTER_OFFLINE_MS, 0));
}

static void test_setup_ends_when_nobody_uses_it(void)
{
    assert(!gateway_setup_is_over(GATEWAY_SETUP_IDLE_MS - 1, 0));
    assert(gateway_setup_is_over(GATEWAY_SETUP_IDLE_MS, 0));
    assert(!gateway_setup_is_over(GATEWAY_SETUP_IDLE_MS + 5000, 5001));
    assert(gateway_setup_is_over(GATEWAY_SETUP_IDLE_MS + 5000, 5000));
}

static void test_setup_ends_even_when_a_phone_stays_connected(void)
{
    assert(!gateway_setup_is_over(GATEWAY_SETUP_MAX_MS - 1, GATEWAY_SETUP_MAX_MS - 1));
    assert(gateway_setup_is_over(GATEWAY_SETUP_MAX_MS, GATEWAY_SETUP_MAX_MS));
}

int main(void)
{
    test_button();
    test_setup_opens_after_a_long_time_offline();
    test_setup_opens_less_often_after_the_first_time();
    test_setup_ends_when_nobody_uses_it();
    test_setup_ends_even_when_a_phone_stays_connected();
    printf("Host tests passed: setup_rules_host_test\n");
    return 0;
}
