#pragma once
#include "sdkconfig.h"
#include "deepstoa_v1.h"

/* One build option switches the development BOOT key to the production key.
 * Production GPIO47 is the normal key; its GPIO8 contact wakes the RTC domain. */
#if CONFIG_DEEPSTOA_WAKE_USE_BOOT
#define DEEPSTOA_WAKE_KEY_PIN DEEPV1_PIN_BOOT
#define DEEPSTOA_WAKE_KEY_LEVEL 0
#define DEEPSTOA_WAKE_KEY_PULLUP GPIO_PULLUP_ENABLE
#define DEEPSTOA_WAKE_KEY_HINT "Press BOOT to unlock"
#else
#define DEEPSTOA_WAKE_KEY_PIN DEEPV1_PIN_BUTTON_POWER
#define DEEPSTOA_WAKE_KEY_LEVEL DEEPV1_BUTTON_ACTIVE_LEVEL
#define DEEPSTOA_WAKE_KEY_PULLUP GPIO_PULLUP_DISABLE
#define DEEPSTOA_WAKE_KEY_HINT "Press power to unlock"
#endif
