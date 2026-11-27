"""Run production Pomodoro transitions with a fake clock, NVS and LVGL timer."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
service = root / "system/services/pomodoro_service"
headers = {
    "app_event.h": "#define APP_EVENT_POMODORO_FINISHED 1\nvoid app_event_fire(int, const void *);\n",
    "esp_log.h": "#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGE(...) ((void)0)\n",
    "esp_timer.h": "#include <stdint.h>\nint64_t esp_timer_get_time(void);\n",
    "lvgl.h": "typedef struct lv_timer_t { int unused; } lv_timer_t;\n"
              "lv_timer_t *lv_timer_create(void (*)(lv_timer_t *), unsigned, void *);\n"
              "void lv_timer_delete(lv_timer_t *);\n",
    "vibration_control.h": "#define VIBRATION_PATTERN_ALARM 1\nvoid vibration_run_pattern(int);\n",
    "flash_store.h": "#include <stdbool.h>\n#include <stddef.h>\n"
                     "bool flash_get_blob(const char *, const char *, void *, size_t);\n"
                     "bool flash_set_blob(const char *, const char *, const void *, size_t);\n",
}
harness = r'''
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "pomodoro_service.c"
static int64_t now;
static unsigned alerts;
static bool saved_valid, write_ok = true, timer_ok = true;
static pomodoro_settings_t saved;
static lv_timer_t timer;
int64_t esp_timer_get_time(void) { return now; }
void app_event_fire(int event, const void *data) { (void)event; (void)data; ++alerts; }
void vibration_run_pattern(int pattern) { (void)pattern; }
lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *), unsigned ms, void *data)
{ (void)cb; (void)ms; (void)data; return timer_ok ? &timer : NULL; }
void lv_timer_delete(lv_timer_t *t) { assert(t == &timer); }
bool flash_get_blob(const char *ns, const char *key, void *out, size_t size)
{ (void)ns; (void)key; assert(size == sizeof(saved)); memcpy(out, &saved, size); return saved_valid; }
bool flash_set_blob(const char *ns, const char *key, const void *data, size_t size)
{ (void)ns; (void)key; assert(size == sizeof(saved));
  if (!write_ok) return false;
  memcpy(&saved, data, size); saved_valid = true; return true; }
int main(void) {
    pomodoro_service_init();
    assert(pomodoro_service_focus_minutes() == 25);
    assert(pomodoro_service_break_minutes() == 5);
    assert(pomodoro_service_remaining_s() == 1500);
    assert(!pomodoro_service_set_minutes(0, 5));
    assert(!pomodoro_service_set_minutes(25, 181));
    write_ok = false;
    assert(!pomodoro_service_set_minutes(30, 10));
    assert(pomodoro_service_remaining_s() == 1500);
    write_ok = true;
    assert(pomodoro_service_set_minutes(30, 10));
    assert(pomodoro_service_remaining_s() == 1800);
    pomodoro_service_toggle();
    now += 10 * 1000000LL;
    pomodoro_service_init(); // Reopening the app must not reset a running timer.
    assert(pomodoro_service_remaining_s() == 1790);
    assert(pomodoro_service_set_minutes(20, 3));
    assert(pomodoro_service_remaining_s() == 1790);
    pomodoro_service_toggle();
    now += 20 * 1000000LL;
    assert(pomodoro_service_remaining_s() == 1790);
    assert(pomodoro_service_set_minutes(15, 2));
    assert(pomodoro_service_remaining_s() == 1790);
    pomodoro_service_toggle();
    now += 1790 * 1000000LL;
    assert(pomodoro_service_state() == POMODORO_FINISHED && alerts == 1);
    assert(!pomodoro_service_is_break());
    pomodoro_service_toggle();
    assert(pomodoro_service_is_break() && pomodoro_service_remaining_s() == 120);
    now += 120 * 1000000LL;
    assert(pomodoro_service_state() == POMODORO_FINISHED && alerts == 2);
    pomodoro_service_toggle();
    assert(!pomodoro_service_is_break() && pomodoro_service_remaining_s() == 900);
    pomodoro_service_reset();
    assert(pomodoro_service_state() == POMODORO_READY);
    assert(pomodoro_service_remaining_s() == 900);
    timer_ok = false;
    pomodoro_service_toggle();
    assert(pomodoro_service_state() == POMODORO_PAUSED);
    memset(&s_pomodoro_ctx, 0, sizeof(s_pomodoro_ctx));
    settings = (pomodoro_settings_t){25, 5};
    pomodoro_service_init();
    assert(pomodoro_service_remaining_s() == 900 && pomodoro_service_break_minutes() == 2);
    memset(&s_pomodoro_ctx, 0, sizeof(s_pomodoro_ctx));
    settings = (pomodoro_settings_t){25, 5}; saved.focus_min = 0;
    pomodoro_service_init();
    assert(pomodoro_service_remaining_s() == 1500 && pomodoro_service_break_minutes() == 5);
    puts("PASS: durations, persistence, validation, save failure, pause, phase transitions and reset");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-pomodoro-") as temp:
    path = Path(temp)
    for name, content in headers.items():
        (path / name).write_text(content, encoding="utf-8")
    source = path / "test.c"
    source.write_text(harness, encoding="utf-8")
    exe = path / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-variable", "-I", str(path), "-I", str(service),
                    str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
