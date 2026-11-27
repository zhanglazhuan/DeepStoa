/* Legacy region helper, now a UI hint producer. No pixel whitelist, forced
 * render re-entry, hardware mode or panel commands are kept in this module. */
#include "lv_epd_region.h"
#include "display_control.h"
#include <stdint.h>

static bool s_active, s_clean;
static lv_obj_t *s_screen, *s_focus;
static uintptr_t s_generation;

static void hint_object(lv_obj_t *object, bool invalidate)
{
    if (!object || !lv_obj_is_valid(object)) return;
    lv_obj_update_layout(object);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    int32_t extra = lv_obj_calculate_ext_draw_size(object, LV_PART_MAIN);
    if (extra > 0) lv_area_increase(&area, extra, extra);
    epd_display_hint_region(&area);
    if (invalidate) lv_obj_invalidate(object);
}

static void begin_async_cb(void *generation)
{
    if ((uintptr_t)generation != s_generation || !s_screen ||
        !lv_obj_is_valid(s_screen) || s_screen != lv_screen_active()) return;
    s_active = true;
    if (s_focus) hint_object(s_focus, false);
    else epd_display_hint_region(NULL);
    if (s_clean) epd_display_request_clean();
    /* Normal LVGL rendering will collect ALL chunks before submission. */
    lv_obj_invalidate(s_screen);
}

static void begin(lv_obj_t *screen, lv_obj_t *focus, bool clean)
{
    if (!screen) return;
    lv_async_call_cancel(begin_async_cb, (void *)s_generation);
    ++s_generation;
    s_active = false;
    s_screen = screen;
    s_focus = focus;
    s_clean = clean;
    lv_async_call(begin_async_cb, (void *)s_generation);
}

void epd_region_begin(lv_obj_t *screen) { begin(screen, NULL, false); }
void epd_region_begin_focus(lv_obj_t *screen, lv_obj_t *focus) { begin(screen, focus, false); }
void epd_region_begin_focus_clean(lv_obj_t *screen, lv_obj_t *focus) { begin(screen, focus, true); }
void epd_region_flush_obj(lv_obj_t *object) { hint_object(object, true); }
void epd_region_flush_area(const lv_area_t *area) { epd_display_hint_region(area); }
void epd_region_end(void)
{
    lv_async_call_cancel(begin_async_cb, (void *)s_generation);
    ++s_generation;
    s_active = false;
    s_screen = s_focus = NULL;
    s_clean = false;
    epd_display_hint_region(NULL);
    lv_obj_invalidate(lv_screen_active());
}
void epd_region_end_full(void) { epd_region_end(); epd_display_request_clean(); }
bool epd_region_is_active(void)
{
    return s_active && s_screen == lv_screen_active();
}
