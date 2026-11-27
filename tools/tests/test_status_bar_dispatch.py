"""Run production status-bar event handlers with UI-thread-only update stubs."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'system/uilv/widgets/lv_status_bar.c').read_text(encoding='utf-8')


def function(signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
typedef int audio_event_t;
typedef int audio_err_t;
typedef int app_event_t;
typedef void lv_timer_t;
enum {AUDIO_EV_STATE_CHANGED,AUDIO_EV_TRACK_CHANGED,APP_EVENT_CLOCK_TICK,APP_EVENT_WIFI_RADIO_CHANGED,APP_EVENT_BATTERY_CHANGED,APP_EVENT_WIFI_CONNECTED,APP_EVENT_WIFI_DISCONNECTED};
static atomic_bool s_wifi_state_dirty, s_time_dirty, s_audio_dirty, s_battery_dirty;
static bool ui;
static unsigned time_updates,wifi_updates,audio_updates,battery_updates;
static void sync_status_refresh_area(void) { assert(ui); }
static void refresh_time_label(void) { assert(ui); ++time_updates; }
typedef struct { bool hidden; } lv_obj_t;
#define LV_OBJ_FLAG_HIDDEN 1
static lv_obj_t icon = {.hidden=true};
static struct { lv_obj_t *wifi_img; } g_status_bar = {&icon};
static bool connected;
static bool wifi_is_connected(void) { assert(ui); ++wifi_updates; return connected; }
static bool lv_obj_has_flag(lv_obj_t *o,int f) { assert(ui&&f==LV_OBJ_FLAG_HIDDEN); return o->hidden; }
static void lv_obj_remove_flag(lv_obj_t *o,int f) { assert(ui&&f==LV_OBJ_FLAG_HIDDEN); o->hidden=false; }
static void lv_obj_add_flag(lv_obj_t *o,int f) { assert(ui&&f==LV_OBJ_FLAG_HIDDEN); o->hidden=true; }
static void update_play_indicator(void) { assert(ui); ++audio_updates; }
static void refresh_battery(void) { assert(ui); ++battery_updates; }
''' + '\n'.join(function(signature) for signature in [
    'static void refresh_wifi_icon(', 'static void on_audio_event(', 'static void on_status_event(', 'static void wifi_state_timer_cb('])
harness += r'''
int main(void) {
    on_audio_event(AUDIO_EV_STATE_CHANGED,0,NULL);
    on_audio_event(AUDIO_EV_TRACK_CHANGED,0,NULL);
    on_status_event(APP_EVENT_CLOCK_TICK,NULL);
    on_status_event(APP_EVENT_WIFI_RADIO_CHANGED,NULL);
    on_status_event(APP_EVENT_BATTERY_CHANGED,NULL);
    on_status_event(APP_EVENT_BATTERY_CHANGED,NULL);
    assert(!time_updates && !wifi_updates && !audio_updates && !battery_updates);
    ui=true; wifi_state_timer_cb(NULL);
    assert(time_updates==1 && wifi_updates==1 && audio_updates==1 && battery_updates==1);
    assert(icon.hidden); // Radio enabled without IP must not show Wi-Fi.
    wifi_state_timer_cb(NULL);
    assert(time_updates==1 && wifi_updates==1 && audio_updates==1 && battery_updates==1);
    ui=false; connected=true; on_status_event(APP_EVENT_WIFI_CONNECTED,NULL);
    assert(icon.hidden); ui=true; wifi_state_timer_cb(NULL); assert(!icon.hidden);
    ui=false; connected=false; on_status_event(APP_EVENT_WIFI_DISCONNECTED,NULL);
    assert(!icon.hidden); ui=true; wifi_state_timer_cb(NULL); assert(icon.hidden);
    ui=false; on_status_event(APP_EVENT_WIFI_RADIO_CHANGED,NULL);
    ui=true; wifi_state_timer_cb(NULL); assert(icon.hidden);
    puts("PASS: clock/Wi-Fi/audio/battery notifications never touch LVGL off the UI thread");
}
'''
with tempfile.TemporaryDirectory(prefix='deepstoa-status-') as temp:
    c = Path(temp) / 'test.c'
    exe = Path(temp) / 'test.exe'
    c.write_text(harness, encoding='utf-8')
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
