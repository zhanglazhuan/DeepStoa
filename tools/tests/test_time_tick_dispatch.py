"""Exercise production tick dispatch: background requests never call UI listeners."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'system/services/time/time_service.c').read_text(encoding='utf-8')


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
#include <stdint.h>
#include <stdatomic.h>
#include <time.h>
#include <stdio.h>
typedef void lv_timer_t;
static atomic_bool s_tick_pending;
static struct { int last_fired_minute; } s_time_ctx = {-1};
static bool valid = true, ui_thread;
static unsigned events;
static uint32_t epoch = 1704067200;
/* Host-only time adapter; the production dispatch code is unchanged. */
static struct tm *host_localtime_r(const time_t *t, struct tm *out) {
    *out = *gmtime(t); return out;
}
#define localtime_r host_localtime_r
static bool service_epoch(uint32_t *out) { *out = epoch; return valid; }
static int hour_in_display_format(int h) { return h; }
static void fire_tick(int h, int m) {
    (void)h; (void)m; assert(ui_thread); ++events;
}
''' + function('static void request_tick(void)') + '\n' + function('static void tick_cb(') + r'''
int main(void) {
    request_tick(); request_tick(); assert(events == 0);
    ui_thread = true; tick_cb(NULL); assert(events == 1);
    tick_cb(NULL); assert(events == 1);
    ui_thread = false; request_tick(); assert(events == 1);
    ui_thread = true; tick_cb(NULL); assert(events == 2);
    tick_cb(NULL); assert(events == 2);
    epoch += 60; tick_cb(NULL); assert(events == 3);
    valid = false; tick_cb(NULL); assert(events == 4);
    tick_cb(NULL); assert(events == 4);
    ui_thread = false; request_tick(); assert(events == 4);
    ui_thread = true; tick_cb(NULL); assert(events == 5);
    puts("PASS: UI-only clock dispatch, same-minute forced sync, coalescing and invalid time");
}
'''
with tempfile.TemporaryDirectory(prefix='deepstoa-time-') as temp:
    c = Path(temp) / 'test.c'
    exe = Path(temp) / 'test.exe'
    c.write_text(harness, encoding='utf-8')
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
