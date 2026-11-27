#include "display_refresh_policy.h"
#include <string.h>

bool epd_refresh_frame_needed(bool force, bool previous_valid,
                              const uint8_t *next, const uint8_t *previous, size_t bytes)
{
    return force || !previous_valid || !next || !previous ||
           memcmp(next, previous, bytes) != 0;
}

static int32_t max_i32(int32_t a, int32_t b) { return a > b ? a : b; }
static int32_t min_i32(int32_t a, int32_t b) { return a < b ? a : b; }

bool epd_refresh_point_in_rect(int32_t x, int32_t y, const epd_refresh_rect_t *area)
{
    return area && x >= area->x1 && x <= area->x2 && y >= area->y1 && y <= area->y2;
}

bool epd_refresh_rect_contains(const epd_refresh_rect_t *outer, const epd_refresh_rect_t *inner)
{
    return inner && inner->x1 <= inner->x2 && inner->y1 <= inner->y2 &&
           epd_refresh_point_in_rect(inner->x1, inner->y1, outer) &&
           epd_refresh_point_in_rect(inner->x2, inner->y2, outer);
}

bool epd_refresh_rect_intersect(const epd_refresh_rect_t *a,
                                const epd_refresh_rect_t *b,
                                epd_refresh_rect_t *result)
{
    if (!a || !b || !result) return false;

    result->x1 = max_i32(a->x1, b->x1);
    result->y1 = max_i32(a->y1, b->y1);
    result->x2 = min_i32(a->x2, b->x2);
    result->y2 = min_i32(a->y2, b->y2);
    return result->x1 <= result->x2 && result->y1 <= result->y2;
}

bool epd_refresh_choose_window(const epd_refresh_rect_t *changed,
                               bool input_only,
                               const epd_refresh_rect_t *input_area,
                               epd_refresh_rect_t *window)
{
    if (!changed || !window) return false;
    if (!input_only) {
        *window = *changed;
        return true;
    }
    epd_refresh_rect_t intersection;
    if (!input_area ||
        !epd_refresh_rect_intersect(changed, input_area, &intersection)) {
        return false;
    }

    /* Differential EPD addressing must remain stable across glyph shapes.
     * The framebuffer still contains only the latest pixels, but the panel
     * always receives the same textarea window. */
    *window = *input_area;
    return true;
}
