#include "pomodoro_service.h"

#include <stdbool.h>
#include "app_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "vibration_control.h"
#include "flash_store.h"

typedef struct {
    uint32_t focus_min;
    uint32_t break_min;
} pomodoro_settings_t;

static pomodoro_settings_t settings = {
    POMODORO_DEFAULT_FOCUS_MIN, POMODORO_DEFAULT_BREAK_MIN
};

static const char *TAG = "pomodoro_service";
typedef struct {
    pomodoro_state_t state;
    uint32_t remaining_s;
    int64_t deadline_us;
    lv_timer_t *tick;
    bool initialized;
    bool is_break;
} pomodoro_ctx_t;

static pomodoro_ctx_t s_pomodoro_ctx = {
    .state = POMODORO_READY,
    .remaining_s = POMODORO_DURATION_S,
};

static void stop_tick(void)
{
    if (s_pomodoro_ctx.tick) {
        lv_timer_delete(s_pomodoro_ctx.tick);
        s_pomodoro_ctx.tick = NULL;
    }
}

static void refresh(void)
{
    if (s_pomodoro_ctx.state != POMODORO_RUNNING) return;
    int64_t left_us = s_pomodoro_ctx.deadline_us - esp_timer_get_time();
    if (left_us <= 0) {
        s_pomodoro_ctx.remaining_s = 0;
        s_pomodoro_ctx.state = POMODORO_FINISHED;
        stop_tick();
        ESP_LOGI(TAG, "session finished");
        vibration_run_pattern(VIBRATION_PATTERN_ALARM);
        app_event_fire(APP_EVENT_POMODORO_FINISHED, NULL);
        return;
    }
    s_pomodoro_ctx.remaining_s = (uint32_t)((left_us + 999999) / 1000000);
}

static void tick(lv_timer_t *timer)
{
    (void)timer;
    refresh();
}

void pomodoro_service_init(void)
{
    if (s_pomodoro_ctx.initialized) return;
    pomodoro_settings_t saved;
    if (flash_get_blob("pomodoro", "durations", &saved, sizeof(saved)) &&
        saved.focus_min >= 1 && saved.focus_min <= POMODORO_MAX_MINUTES &&
        saved.break_min >= 1 && saved.break_min <= POMODORO_MAX_MINUTES)
        settings = saved;
    s_pomodoro_ctx.initialized = true;
    s_pomodoro_ctx.state = POMODORO_READY;
    s_pomodoro_ctx.remaining_s = settings.focus_min * 60U;
}

void pomodoro_service_toggle(void)
{
    pomodoro_service_init();
    refresh();
    if (s_pomodoro_ctx.state == POMODORO_RUNNING) {
        s_pomodoro_ctx.state = POMODORO_PAUSED;
        stop_tick();
        return;
    }
    if (s_pomodoro_ctx.state == POMODORO_FINISHED || s_pomodoro_ctx.remaining_s == 0) {
        s_pomodoro_ctx.is_break = !s_pomodoro_ctx.is_break;
        s_pomodoro_ctx.remaining_s = (s_pomodoro_ctx.is_break ? settings.break_min : settings.focus_min) * 60U;
    }
    s_pomodoro_ctx.deadline_us = esp_timer_get_time() + (int64_t)s_pomodoro_ctx.remaining_s * 1000000;
    s_pomodoro_ctx.state = POMODORO_RUNNING;
    if (!s_pomodoro_ctx.tick) s_pomodoro_ctx.tick = lv_timer_create(tick, 250, NULL);
    if (!s_pomodoro_ctx.tick) {
        s_pomodoro_ctx.state = POMODORO_PAUSED;
        ESP_LOGE(TAG, "could not create timer");
    }
}

void pomodoro_service_reset(void)
{
    pomodoro_service_init();
    stop_tick();
    s_pomodoro_ctx.state = POMODORO_READY;
    s_pomodoro_ctx.is_break = false;
    s_pomodoro_ctx.remaining_s = settings.focus_min * 60U;
    s_pomodoro_ctx.deadline_us = 0;
}

pomodoro_state_t pomodoro_service_state(void)
{
    refresh();
    return s_pomodoro_ctx.state;
}

uint32_t pomodoro_service_remaining_s(void)
{
    refresh();
    return s_pomodoro_ctx.remaining_s;
}

bool pomodoro_service_is_break(void) { return s_pomodoro_ctx.is_break; }
unsigned pomodoro_service_focus_minutes(void) { pomodoro_service_init(); return settings.focus_min; }
unsigned pomodoro_service_break_minutes(void) { pomodoro_service_init(); return settings.break_min; }

bool pomodoro_service_set_minutes(unsigned focus, unsigned rest)
{
    if (focus < 1 || focus > POMODORO_MAX_MINUTES || rest < 1 || rest > POMODORO_MAX_MINUTES)
        return false;
    pomodoro_service_init();
    pomodoro_settings_t next = {focus, rest};
    if (!flash_set_blob("pomodoro", "durations", &next, sizeof(next))) return false;
    settings = next;
    if (s_pomodoro_ctx.state == POMODORO_READY)
        s_pomodoro_ctx.remaining_s = settings.focus_min * 60U;
    return true;
}
