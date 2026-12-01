// system/controller/touch_control.h
// Touch controller — LVGL input device wrapper
// Ported from D:\Codes\EPOS\epos\drivers\epd_touch_control.h

#ifndef TOUCH_CONTROL_H
#define TOUCH_CONTROL_H

#include <lvgl.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

extern lv_indev_t *touch_indev;
extern lv_group_t *input_group;

void touch_control_init(void);
/* UI thread only. Off blocks reads even if chip sleep fails. On resets the
 * V1.1 touch controller through AW9523, then resumes input only on success. */
esp_err_t touch_control_set_power(bool on);
/* Called in the LVGL input read context, independently of widget events.
 * Return true to consume the current touch sequence. Do not change UI here. */
typedef bool (*touch_observer_t)(const lv_point_t *point, bool pressed);
void touch_control_set_observer(touch_observer_t observer);
/* Runs before the gesture observer; may consume touch, but must not change UI. */
void touch_control_set_interceptor(touch_observer_t interceptor);
/* System modal receives touches directly; suspend lockscreen/edge gestures. */
void touch_control_set_modal(bool modal);
bool touch_control_is_modal(void);

#ifdef __cplusplus
}
#endif

#endif
