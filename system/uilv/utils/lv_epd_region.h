#ifndef LV_EPD_REGION_H
#define LV_EPD_REGION_H

#include <stdbool.h>
#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

/* UI task only. Region requests are stable-window hints for the scheduler,
 * not framebuffer clipping or a global hardware mode. Changes elsewhere
 * (status bar, buttons, dialogs) are always preserved in the committed frame.
 * begin is deferred safely during page construction; stale calls are canceled.
 * End removes the hint and invalidates the page; it does not force a waveform. */
void epd_region_begin(lv_obj_t *screen);
void epd_region_begin_focus(lv_obj_t *screen, lv_obj_t *focus_obj);
void epd_region_begin_focus_clean(lv_obj_t *screen, lv_obj_t *focus_obj);
void epd_region_flush_obj(lv_obj_t *obj);
/* Registers a hint; caller invalidates the changed UI objects as usual. */
void epd_region_flush_area(const lv_area_t *area);
void epd_region_end(void);
/* One clean transaction for the next complete frame; never a sticky FULL mode. */
void epd_region_end_full(void);
bool epd_region_is_active(void);

#ifdef __cplusplus
}
#endif
#endif
