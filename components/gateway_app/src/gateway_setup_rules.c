#include "gateway_setup_rules.h"

gateway_button_action_t gateway_button_step(uint32_t *held_ms, bool pressed, uint32_t step_ms)
{
    uint32_t before = *held_ms;
    if (!pressed) {
        *held_ms = 0;
        return before >= GATEWAY_BUTTON_SETUP_MS && before < GATEWAY_BUTTON_CLEAR_PASSWORD_MS ? GATEWAY_BUTTON_SETUP
                                                                                            : GATEWAY_BUTTON_NONE;
    }
    if (before >= GATEWAY_BUTTON_CLEAR_PASSWORD_MS) {
        return GATEWAY_BUTTON_NONE;
    }
    *held_ms = before + step_ms;
    return *held_ms >= GATEWAY_BUTTON_CLEAR_PASSWORD_MS ? GATEWAY_BUTTON_CLEAR_PASSWORD : GATEWAY_BUTTON_NONE;
}

bool gateway_setup_is_due(bool opened_before, int64_t now_ms, int64_t online_ms)
{
    return now_ms - online_ms >= (opened_before ? GATEWAY_SETUP_AGAIN_AFTER_OFFLINE_MS : GATEWAY_SETUP_AFTER_OFFLINE_MS);
}

bool gateway_setup_is_over(int64_t now_ms, int64_t client_ms)
{
    return now_ms - client_ms >= GATEWAY_SETUP_IDLE_MS || now_ms >= GATEWAY_SETUP_MAX_MS;
}
