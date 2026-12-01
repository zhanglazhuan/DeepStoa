#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Keep the persisted cfg_wp layout compatible with existing Settings. */
typedef struct {
    char lock_screen_type[16];
    char wallpaper_folder[256];
    char frequency[16];
    char order[16];
} wallpaper_preferences_t;

/* UI thread only. The service copies configuration; it never retains app data. */
esp_err_t lockscreen_init(void);
void lockscreen_set_preferences(const wallpaper_preferences_t *preferences);
void lockscreen_set_idle_minutes(int minutes);
void lockscreen_show(void);
bool lockscreen_is_visible(void);
