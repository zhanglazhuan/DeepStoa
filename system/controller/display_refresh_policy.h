#ifndef DISPLAY_REFRESH_POLICY_H
#define DISPLAY_REFRESH_POLICY_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

bool epd_refresh_frame_needed(bool force, bool previous_valid,
                              const uint8_t *next, const uint8_t *previous, size_t bytes);

typedef struct {
    int32_t x1;
    int32_t y1;
    int32_t x2;
    int32_t y2;
} epd_refresh_rect_t;

bool epd_refresh_point_in_rect(int32_t x, int32_t y, const epd_refresh_rect_t *area);
bool epd_refresh_rect_contains(const epd_refresh_rect_t *outer, const epd_refresh_rect_t *inner);

bool epd_refresh_rect_intersect(const epd_refresh_rect_t *a,
                                const epd_refresh_rect_t *b,
                                epd_refresh_rect_t *result);

bool epd_refresh_choose_window(const epd_refresh_rect_t *changed,
                               bool input_only,
                               const epd_refresh_rect_t *input_area,
                               epd_refresh_rect_t *window);

#endif
