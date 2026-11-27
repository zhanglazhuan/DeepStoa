// system/controller/touch_control.h
// Touch controller — LVGL input device wrapper
// Ported from D:\Codes\EPOS\epos\drivers\epd_touch_control.h

#ifndef TOUCH_CONTROL_H
#define TOUCH_CONTROL_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

extern lv_indev_t *touch_indev;
extern lv_group_t *input_group;

void touch_control_init(void);
void touch_control_set_power(bool on);
/* Called in the LVGL input read context, independently of widget events.
 * Return true to consume the current touch sequence. Do not change UI here. */
typedef bool (*touch_observer_t)(const lv_point_t *point, bool pressed);
void touch_control_set_observer(touch_observer_t observer);

#ifdef __cplusplus
}
#endif

#endif
