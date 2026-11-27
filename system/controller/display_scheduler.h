#ifndef DISPLAY_SCHEDULER_H
#define DISPLAY_SCHEDULER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "display_refresh_policy.h"

#define DISPLAY_PANEL_WIDTH 480
#define DISPLAY_PANEL_HEIGHT 800
#define DISPLAY_PLANE_BYTES ((DISPLAY_PANEL_WIDTH * DISPLAY_PANEL_HEIGHT) / 8)
#define DISPLAY_PANEL_STRIDE (DISPLAY_PANEL_HEIGHT / 8)
#define DISPLAY_MAX_WINDOWS 8
#define DISPLAY_MAX_HINTS 2
#define DISPLAY_FRAME_BUFFERS 7

typedef enum { DISPLAY_MONO, DISPLAY_GRAY } display_format_t;
typedef enum { DISPLAY_AUTO, DISPLAY_CLEAN, DISPLAY_FAST } display_quality_t;
typedef enum {
    DISPLAY_PLAN_NONE, DISPLAY_PLAN_WINDOWS, DISPLAY_PLAN_WHOLE,
    DISPLAY_PLAN_CLEAN, DISPLAY_PLAN_FAST, DISPLAY_PLAN_GRAY
} display_plan_kind_t;

typedef struct {
    display_plan_kind_t kind;
    bool sleep_after; /* Sleep only after every waveform and baseline completes. */
    unsigned count;
    epd_refresh_rect_t windows[DISPLAY_MAX_WINDOWS]; /* Physical panel coords. */
} display_plan_t;

typedef struct {
    uint32_t sequence, scene;
    display_format_t format;
    display_quality_t quality;
    bool sleep_after;
    unsigned hint_count;
    epd_refresh_rect_t hints[DISPLAY_MAX_HINTS];
} display_frame_info_t;

/* No allocation, LVGL or RTOS calls. The owner serializes these operations.
 * render is UI-owned; active/presented are hardware-owned between take/finish.
 * desired is the sole replaceable pending frame, never a FIFO of stale ticks. */
typedef struct {
    uint8_t *render;
    uint8_t *desired[2], *active[2], *presented[2];
    display_frame_info_t desired_info, active_info, presented_info;
    uint32_t scene, sequence;
    bool pending, in_flight, presented_valid, has_desired, faulted;
    unsigned failures;
    uint32_t coalesced, skipped, rejected;
} display_scheduler_t;

void display_scheduler_init(display_scheduler_t *s, uint8_t *buffers[DISPLAY_FRAME_BUFFERS]);
void display_scheduler_new_scene(display_scheduler_t *s);
void display_scheduler_submit(display_scheduler_t *s, display_format_t format,
                              display_quality_t quality,
                              const epd_refresh_rect_t *hints, unsigned hint_count);
void display_scheduler_submit_with_sleep(display_scheduler_t *s, display_format_t format,
                              display_quality_t quality,
                              const epd_refresh_rect_t *hints, unsigned hint_count, bool sleep_after);
bool display_scheduler_take(display_scheduler_t *s);
void display_scheduler_plan(const display_scheduler_t *s, bool allow_windows, display_plan_t *plan);
void display_scheduler_finish(display_scheduler_t *s, bool success);
/* Invalid/unsupported requests did not touch the panel; preserve its baseline. */
void display_scheduler_reject(display_scheduler_t *s);
void display_scheduler_retry(display_scheduler_t *s);

/* Canonical storage is physical x * stride + y/8, matching the existing panel.
 * orientation uses portrait, landscape, portrait-inverted, landscape-inverted. */
bool display_map_point(unsigned orientation, int32_t x, int32_t y, int32_t *px, int32_t *py);
bool display_map_area(unsigned orientation, const epd_refresh_rect_t *screen, epd_refresh_rect_t *panel);
void display_frame_write_i1(uint8_t *frame, unsigned orientation,
                            const epd_refresh_rect_t *area, const uint8_t *pixels, size_t stride);
void display_frame_apply_window(uint8_t *destination, const uint8_t *source,
                                const epd_refresh_rect_t *window);

#endif
