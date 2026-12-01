#include "power_policy.h"

void power_policy_update(power_policy_t *p, int percent, bool usb)
{
    if (p->locked) {
        if (usb && percent >= POWER_RECOVERY_PERCENT) {
            p->locked = false;
            p->warning_acknowledged = true;
        }
        p->warning = false;
        return;
    }
    if (percent < 0) return;
    if (percent <= POWER_CRITICAL_PERCENT) {
        p->locked = true;
        p->warning = false;
    } else {
        if (percent >= POWER_WARNING_REARM_PERCENT) p->warning_acknowledged = false;
        /* Once shown, the 10% warning requires OK, even if the voltage rises. */
        if (percent <= POWER_WARNING_PERCENT && !p->warning_acknowledged) p->warning = true;
    }
}

void power_policy_acknowledge(power_policy_t *p)
{
    p->warning = false;
    p->warning_acknowledged = true;
}
