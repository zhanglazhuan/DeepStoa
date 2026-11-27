#ifndef DISPLAY_PANEL_DRIVER_H
#define DISPLAY_PANEL_DRIVER_H

#include "display_panel_types.h"
#include "display_scheduler.h"

typedef enum { DISPLAY_INIT_MONO, DISPLAY_INIT_FAST, DISPLAY_INIT_GRAY } display_init_t;
typedef enum { DISPLAY_START_ERROR = -1, DISPLAY_START_COMPLETE, DISPLAY_START_PENDING } display_start_t;
typedef struct { display_start_t state; display_error_t error; } display_start_result_t;

/* Small injected backend, inspired by FreeInk's PanelDriver split contract.
 * Context and descriptor outlive the panel. No backend may retain UI buffers.
 * COMPLETE means the waveform ended inline. PENDING REQUIRES finish(), even
 * when BUSY already reads idle: post-waveform work must not be bypassed. */
typedef struct {
    display_error_t (*open)(void *context);
    void (*begin)(void *context);
    display_error_t (*wait_ready)(void *context);
    display_error_t (*initialize)(void *context, display_init_t mode);
    display_start_result_t (*start)(void *context, display_plan_kind_t mode,
                                    const epd_refresh_rect_t *window,
                                    const uint8_t *plane0, const uint8_t *plane1);
    display_error_t (*finish)(void *context);
    display_error_t (*seed_previous)(void *context, const uint8_t *frame);
    display_error_t (*sleep)(void *context);
} display_driver_ops_t;

typedef struct {
    display_capabilities_t capabilities;
    display_driver_ops_t ops;
} display_panel_driver_t;

typedef struct {
    const char *name, *panel_name;
    const display_panel_driver_t *driver;
    void *driver_context;
    bool enable_windows;
    bool windows_qualified, gray_qualified;
    bool require_qualified_windows;
} display_panel_config_t;

/* Existing vendor routines remain the sole owner of register/LUT values. */
extern const display_panel_driver_t display_gdem0397t81p_driver;

#endif
