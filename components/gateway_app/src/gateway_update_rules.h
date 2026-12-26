#pragma once

#include <stdbool.h>
#include <stdint.h>

/* A new firmware is kept after working this long without a break. */
#define GATEWAY_UPDATE_STABLE_MS (60LL * 1000)
/* After this long since start, a firmware that is not working at the moment is given up. */
#define GATEWAY_UPDATE_DEADLINE_MS (5LL * 60 * 1000)

/* Longer than the rules above can take. Past it the check itself is stuck, and a reset ends the trial. */
#define GATEWAY_UPDATE_HARD_DEADLINE_MS (7LL * 60 * 1000)

typedef enum {
    GATEWAY_UPDATE_WAIT = 0,
    GATEWAY_UPDATE_KEEP,
    GATEWAY_UPDATE_ROLL_BACK,
} gateway_update_verdict_t;

typedef struct {
    bool working;
    int64_t working_since_ms;
} gateway_update_rules_t;

/* Call regularly with the time since start. Zero-initialize *rules before the first call. */
gateway_update_verdict_t gateway_update_rules_step(gateway_update_rules_t *rules, int64_t now_ms, bool working);
