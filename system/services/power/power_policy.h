#pragma once
#include <stdbool.h>

#define POWER_WARNING_PERCENT 10
#define POWER_CRITICAL_PERCENT 5
#define POWER_RECOVERY_PERCENT 10
#define POWER_WARNING_REARM_PERCENT 15
#define POWER_SHUTDOWN_DELAY_US (30LL * 1000000)
#define POWER_CHARGE_POLL_US (5LL * 60 * 1000000)

typedef struct {
    bool locked;
    bool warning;
    bool warning_acknowledged;
} power_policy_t;

/* Negative percentage is unknown; it must never create a low-battery event.
 * A latched lock survives unknown readings and voltage rebound until charged. */
void power_policy_update(power_policy_t *policy, int percent, bool usb);
void power_policy_acknowledge(power_policy_t *policy);
