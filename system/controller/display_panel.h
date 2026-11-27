#ifndef DISPLAY_PANEL_H
#define DISPLAY_PANEL_H

#include "display_panel_driver.h"

typedef enum {
    DISPLAY_PANEL_UNKNOWN, DISPLAY_PANEL_MONO, DISPLAY_PANEL_FAST_MONO, DISPLAY_PANEL_GRAY,
    DISPLAY_PANEL_SLEEPING, DISPLAY_PANEL_FAULT
} display_panel_state_t;

typedef struct {
    display_panel_state_t state;
    uint8_t *working; /* Last physical monochrome image, updated per window. */
    uint32_t activations;
    display_panel_config_t config;
    bool configured, active, deferred, committed;
    display_error_t error;
    display_phase_t phase;
    display_plan_t transaction;
    const uint8_t *plane0, *plane1;
    unsigned step;
} display_panel_t;

/* All calls, including open/sleep/recovery, belong to the sole panel task. */
void display_panel_open(display_panel_t *panel, uint8_t *working);
bool display_panel_open_with_config(display_panel_t *panel, uint8_t *working,
                                     const display_panel_config_t *config);
bool display_panel_get_info(const display_panel_t *panel, display_panel_info_t *info);
bool display_panel_windows_allowed(const display_panel_t *panel);
/* Snapshot plane pointers remain immutable until finish returns. BUSY idle is
 * not completion: finish also synchronizes the baseline and remaining windows,
 * then performs an optional sleep_after. The next changed frame wakes cleanly. */
display_start_t display_panel_start(display_panel_t *panel, const display_plan_t *plan,
                                    const uint8_t *plane0, const uint8_t *plane1);
bool display_panel_finish(display_panel_t *panel);
bool display_panel_committed(const display_panel_t *panel);
bool display_error_retryable(display_error_t error);
const char *display_error_name(display_error_t error);
bool display_panel_present(display_panel_t *panel, const display_plan_t *plan,
                            const uint8_t *plane0, const uint8_t *plane1);
bool display_panel_sleep(display_panel_t *panel);
bool display_panel_forget(display_panel_t *panel);

#endif
