#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* LVGL thread only. Initialize after battery, fonts and FlashDB, before
 * mounting SD or starting apps/radios. Battery events drive policy changes;
 * a paused LVGL timer runs only for pending warnings/shutdown. */
/* Release the audio rail hold before display/shared-board initialization. */
void power_prepare_boot(void);
esp_err_t power_init(void);
bool power_boot_allowed(void);
void power_mark_system_ready(void);
/* Once true, keep running lv_timer_handler() but stop USB processing. The
 * service pauses other LVGL timers while its shutdown timer drains hardware. */
bool power_is_shutting_down(void);
