#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* GPIO interrupt -> one-shot debounce timer -> generation-tagged queue.
 * Only init/arm/take run on the LVGL thread; no GUI calls from interrupt/timer. */
esp_err_t wake_key_init(void);
void wake_key_arm(bool armed);
bool wake_key_take_press(void);
