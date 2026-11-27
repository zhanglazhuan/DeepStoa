// system/controller/display_control.h
// E-ink display controller — LVGL display driver for GDEM0397T81P
// Ported from D:\Codes\EPOS\epos\drivers\epd_display_control.h

#ifndef DISPLAY_CONTROL_H
#define DISPLAY_CONTROL_H

#include <stdint.h>
#include <stdbool.h>
#include <lvgl.h>
#include "display_panel_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// ── Display resolution (GDEM0397T81P: 480×800) ────────────────────────
#define LCD_H_RES  480
#define LCD_V_RES  800

// ── Orientation ────────────────────────────────────────────────────────
typedef enum {
    EPD_ORIENT_PORTRAIT = 0,
    EPD_ORIENT_LANDSCAPE,
    EPD_ORIENT_PORTRAIT_INVERTED,
    EPD_ORIENT_LANDSCAPE_INVERTED,
} epd_orientation_t;

// ── Flush mode ─────────────────────────────────────────────────────────
typedef enum {
    EPD_FLUSH_MODE_FULL = 0,
    EPD_FLUSH_MODE_FAST,
    EPD_FLUSH_MODE_PARTIAL_ALL,
    EPD_FLUSH_MODE_PARTIAL_WIN,
    EPD_FLUSH_MODE_4G,
} epd_flush_mode_t;

// ── Display state ──────────────────────────────────────────────────────
typedef enum {
    DISPLAY_STATE_SLEEPING = 0,
    DISPLAY_STATE_AWAKE,
    DISPLAY_STATE_POWERED_OFF,
} display_state_t;

// ── API ────────────────────────────────────────────────────────────────
void display_control_init(void);
void display_control_deinit(void);

/* UI task only: a scene cancels obsolete pending frames, never an active SPI
 * transaction. Clean is a one-shot requirement on the next complete LVGL frame. */
void epd_display_scene_changed(void);
void epd_display_request_clean(void);
/* UI task only: next complete frame uses FAST (or CLEAN if unsupported), then
 * sleeps the panel. The MCU stays awake; the next changed frame wakes CLEAN. */
void epd_display_request_fast_sleep(void);
void epd_display_hint_region(const lv_area_t *area);
void epd_display_set_status_area(const lv_area_t *area);

typedef struct {
    uint32_t submitted, presented, coalesced, skipped, rejected, physical_updates;
    uint32_t scene;
    bool pending, in_flight, faulted;
    unsigned consecutive_failures;
    display_error_t last_error;
    display_phase_t last_phase;
} epd_display_stats_t;
bool epd_display_get_stats(epd_display_stats_t *stats);
/* Immutable backend/board descriptor, including supported vs qualified features. */
bool epd_display_get_panel_info(display_panel_info_t *info);

void epd_display_set_orientation(epd_orientation_t orient);
epd_orientation_t epd_display_get_orientation(void);

/* Legacy source-compatible requests. There is no persistent hardware mode. */
void epd_display_set_flush_mode(epd_flush_mode_t mode);
void epd_display_set_flush_mode_next_frame(epd_flush_mode_t mode);
/* Establish the transition using a full waveform instead of partial refresh. */
void epd_display_set_flush_mode_next_frame_with_base(epd_flush_mode_t mode, bool full_base);
epd_flush_mode_t epd_display_get_flush_mode(void);

void epd_display_clear_buffer(void);
void epd_display_flush_once(epd_flush_mode_t mode);
void epd_display_sync_base(void);
/* Count activations of completed transactions (a window plan can activate more
 * than once). Check stats.in_flight as well before interpreting zero as idle. */
uint32_t epd_display_get_refresh_count(void);
bool epd_display_is_idle(void);
void epd_display_set_refresh_trace(bool enabled);
/* Legacy aliases for region hints. They never discard pixels outside a region. */
void epd_display_set_refresh_area(bool enable, const lv_area_t *area);
/* Persistent system overlay allowed alongside a page's window; NULL disables it. */
void epd_display_set_overlay_area(const lv_area_t *area);

void epd_display_show_4gray_image(const uint8_t *image_2bpp);
void epd_display_show_4gray_buffers(const uint8_t *ram1, const uint8_t *ram2);
void epd_display_enter_4gray_mode(void);
void epd_display_exit_4gray_mode(void);

uint16_t epd_display_control_get_vertical_resolution(void);
uint16_t epd_display_control_get_horizontal_resolution(void);

/* Thread-safe asynchronous power requests; return means accepted, not completed. */
int  epd_display_control_sleep_ctrl(bool on);
int  epd_display_control_pwr_ctrl(bool on);
int  epd_display_control_set_render_enabled(bool on);

#ifdef __cplusplus
}
#endif

#endif
