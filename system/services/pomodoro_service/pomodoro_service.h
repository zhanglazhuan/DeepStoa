#ifndef POMODORO_SERVICE_H
#define POMODORO_SERVICE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POMODORO_DURATION_S (25U * 60U)
#define POMODORO_DEFAULT_FOCUS_MIN 25U
#define POMODORO_DEFAULT_BREAK_MIN 5U
#define POMODORO_MAX_MINUTES 180U

typedef enum {
    POMODORO_READY,
    POMODORO_RUNNING,
    POMODORO_PAUSED,
    POMODORO_FINISHED,
} pomodoro_state_t;

/* All calls run on the LVGL thread. State survives closing the app. */
void pomodoro_service_init(void);
void pomodoro_service_toggle(void);
void pomodoro_service_reset(void);
pomodoro_state_t pomodoro_service_state(void);
uint32_t pomodoro_service_remaining_s(void);
bool pomodoro_service_is_break(void);
unsigned pomodoro_service_focus_minutes(void);
unsigned pomodoro_service_break_minutes(void);
/* Persist both durations; active/paused sessions retain their remaining time. */
bool pomodoro_service_set_minutes(unsigned focus, unsigned rest);

#ifdef __cplusplus
}
#endif

#endif
