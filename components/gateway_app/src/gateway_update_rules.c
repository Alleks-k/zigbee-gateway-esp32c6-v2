#include "gateway_update_rules.h"

gateway_update_verdict_t gateway_update_rules_step(gateway_update_rules_t *rules, int64_t now_ms, bool working)
{
    if (!working) {
        rules->working = false;
        return now_ms >= GATEWAY_UPDATE_DEADLINE_MS ? GATEWAY_UPDATE_ROLL_BACK : GATEWAY_UPDATE_WAIT;
    }
    if (!rules->working) {
        rules->working = true;
        rules->working_since_ms = now_ms;
    }
    return now_ms - rules->working_since_ms >= GATEWAY_UPDATE_STABLE_MS ? GATEWAY_UPDATE_KEEP : GATEWAY_UPDATE_WAIT;
}
