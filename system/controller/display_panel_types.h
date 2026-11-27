#ifndef DISPLAY_PANEL_TYPES_H
#define DISPLAY_PANEL_TYPES_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DISPLAY_ERROR_NONE, DISPLAY_ERROR_BUSY_TIMEOUT, DISPLAY_ERROR_IO,
    DISPLAY_ERROR_UNSUPPORTED, DISPLAY_ERROR_INVALID_REQUEST, DISPLAY_ERROR_BUSY
} display_error_t;

typedef enum {
    DISPLAY_PHASE_IDLE, DISPLAY_PHASE_OPEN, DISPLAY_PHASE_PREFLIGHT,
    DISPLAY_PHASE_INITIALIZE, DISPLAY_PHASE_START, DISPLAY_PHASE_FINISH,
    DISPLAY_PHASE_BASELINE, DISPLAY_PHASE_SLEEP
} display_phase_t;

typedef struct {
    const char *driver_name, *controller_name;
    uint16_t width, height, stride_bytes;
    uint32_t plane_bytes;
    uint8_t window_align_x, window_align_y;
    uint8_t gray_levels;
    bool mono_windows, fast_full, absolute_gray, gray_overlay;
    uint32_t deferred_modes; /* Bit n: display_plan_kind_t n can defer. */
} display_capabilities_t;

typedef struct {
    const char *profile_name, *panel_name;
    display_capabilities_t capabilities;
    bool windows_enabled, windows_qualified, gray_qualified;
} display_panel_info_t;

#endif
