"""Exercise production V1.1 battery sampling/events and status-bar rendering."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
status = (root / "system/uilv/widgets/lv_status_bar.c").read_text(encoding="utf-8")


def function(signature):
    start = status.index(signature)
    end = status.index("{", start) + 1
    depth = 1
    while depth:
        depth += (status[end] == "{") - (status[end] == "}")
        end += 1
    return status[start:end]


mock = r'''
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
const char *esp_err_to_name(esp_err_t err);
int64_t esp_timer_get_time(void);
typedef void *adc_oneshot_unit_handle_t;
typedef void *adc_cali_handle_t;
typedef int adc_unit_t;
typedef int adc_channel_t;
#define ADC_ATTEN_DB_12 12
#define ADC_BITWIDTH_12 12
typedef struct { int unit_id; } adc_oneshot_unit_init_cfg_t;
typedef struct { int atten, bitwidth; } adc_oneshot_chan_cfg_t;
typedef struct { int unit_id, chan, atten, bitwidth; } adc_cali_curve_fitting_config_t;
esp_err_t adc_oneshot_io_to_channel(int, adc_unit_t *, adc_channel_t *);
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *, adc_oneshot_unit_handle_t *);
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t, int, const adc_oneshot_chan_cfg_t *);
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t, int, int *);
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t, int, int *);
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *, adc_cali_handle_t *);
esp_err_t adc_cali_delete_scheme_curve_fitting(adc_cali_handle_t);
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t);
#define DEEPV1_PIN_BATTERY_SENSE 7
#define DEEPV1_AW_PIN_USB_DETECT 8
#define DEEPV1_AW_PIN_CHARGE 9
#define AW9523_GET_BIT(pin) ((pin) & 7)
void *aw9523_get_i2c_bus(void);
esp_err_t aw9523_read_port_checked(uint8_t, uint8_t *);
typedef struct lv_timer_t { void (*cb)(struct lv_timer_t *); unsigned period; } lv_timer_t;
lv_timer_t *lv_timer_create(void (*)(lv_timer_t *), unsigned, void *);
typedef struct { char text[8]; const void *src; bool hidden; } lv_obj_t;
#define LV_OBJ_FLAG_HIDDEN 1
const char *lv_label_get_text(lv_obj_t *);
void lv_label_set_text(lv_obj_t *, const char *);
const void *lv_image_get_src(lv_obj_t *);
void lv_image_set_src(lv_obj_t *, const void *);
bool lv_obj_has_flag(lv_obj_t *, int);
void lv_obj_add_flag(lv_obj_t *, int);
void lv_obj_remove_flag(lv_obj_t *, int);
'''
harness = r'''
#include "mock.h"
#include "battery.c"
static int64_t now;
static unsigned events, reads, units, timers, deleted, label_writes, image_writes, flag_writes;
static int adc_mv = 2021, fail_reads;
static bool i2c_ok = true, calibration_ok = true, timer_ok = true;
static uint8_t port_value;
static app_event_battery_t last_event;
static lv_timer_t timer;
const char *esp_err_to_name(esp_err_t err) { (void)err; return "error"; }
int64_t esp_timer_get_time(void) { return now; }
esp_err_t adc_oneshot_io_to_channel(int gpio, adc_unit_t *u, adc_channel_t *c)
{ assert(gpio == 7); *u = 0; *c = 6; return ESP_OK; }
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *cfg, adc_oneshot_unit_handle_t *out)
{ assert(cfg->unit_id == 0); ++units; *out = (void *)1; return ESP_OK; }
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t h, int ch, const adc_oneshot_chan_cfg_t *cfg)
{ assert(h && ch == 6 && cfg->atten == 12 && cfg->bitwidth == 12); return ESP_OK; }
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t h, int ch, int *out)
{ assert(h && ch == 6); ++reads; if (fail_reads > 0) { --fail_reads; return ESP_FAIL; }
  *out = adc_mv; return ESP_OK; }
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t h, int raw, int *out)
{ assert(h); *out = raw; return ESP_OK; }
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *cfg, adc_cali_handle_t *out)
{ assert(cfg->unit_id == 0 && cfg->chan == 6); if (!calibration_ok) return ESP_FAIL;
  *out = (void *)2; return ESP_OK; }
esp_err_t adc_cali_delete_scheme_curve_fitting(adc_cali_handle_t h) { assert(h); return ESP_OK; }
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t h) { assert(h); ++deleted; return ESP_OK; }
void *aw9523_get_i2c_bus(void) { return (void *)3; }
esp_err_t aw9523_read_port_checked(uint8_t port, uint8_t *out)
{ assert(port == 1); *out = port_value; return i2c_ok ? ESP_OK : ESP_FAIL; }
lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *), unsigned period, void *data)
{ (void)data; ++timers; timer = (lv_timer_t){cb, period}; return timer_ok ? &timer : NULL; }
void app_event_fire(app_event_t event, const void *data)
{ assert(event == APP_EVENT_BATTERY_CHANGED); ++events; last_event = *(const app_event_battery_t *)data; }

static const int battery_0, battery_1, battery_2, battery_3, battery_4, battery_5, battery_6, battery_full;
#define EPOS_LV_IMG_USE(name) (&name)
static struct { lv_obj_t *bat_lbl, *bat_img, *charge_lbl; } g_status_bar;
const char *lv_label_get_text(lv_obj_t *o) { return o->text; }
void lv_label_set_text(lv_obj_t *o, const char *text) { ++label_writes; strcpy(o->text, text); }
const void *lv_image_get_src(lv_obj_t *o) { return o->src; }
void lv_image_set_src(lv_obj_t *o, const void *src) { ++image_writes; o->src = src; }
bool lv_obj_has_flag(lv_obj_t *o, int flag) { (void)flag; return o->hidden; }
void lv_obj_add_flag(lv_obj_t *o, int flag) { (void)flag; ++flag_writes; o->hidden = true; }
void lv_obj_remove_flag(lv_obj_t *o, int flag) { (void)flag; ++flag_writes; o->hidden = false; }
''' + function("static const void *get_battery_icon(") + "\n" + function("static void refresh_battery(") + r'''
int main(void) {
    assert(battery_get_percent() == -1);
    battery_init();
    assert(events == 1 && last_event.percent == 88 && last_event.charging && last_event.charging_known);
    assert(last_event.usb_known && last_event.usb_connected);
    assert(battery_usb_is_known() && battery_usb_is_connected());
    assert(units == 1 && reads == 32 && timer.period == 5000);
    battery_init(); assert(units == 1 && timers == 1);
    now = 5000000; timer.cb(&timer); assert(events == 1 && reads == 32);
    port_value = 1; timer.cb(&timer); // USB absent; CHAG alone must not mean charging.
    assert(events == 2 && !battery_is_charging() && battery_charging_is_known());
    assert(battery_usb_is_known() && !battery_usb_is_connected());
    i2c_ok = false; timer.cb(&timer);
    assert(events == 3 && !last_event.charging_known && battery_get_percent() == 88);
    assert(!battery_usb_is_known() && !battery_usb_is_connected());
    i2c_ok = true; port_value = 2; timer.cb(&timer); // USB present, CHAG inactive.
    assert(events == 4 && !last_event.charging && last_event.charging_known);
    assert(battery_usb_is_connected()); // Full charger can release CHAG without unplugging.
    port_value = 0; timer.cb(&timer); assert(events == 5 && last_event.charging);
    now = 60000000; timer.cb(&timer); assert(reads == 32); // No 60-second voltage sampling.
    now = 299000000; timer.cb(&timer); assert(reads == 32);
    now = 300000000; adc_mv = 1900; timer.cb(&timer);
    assert(events == 6 && battery_get_percent() == 60 && reads == 64);
    now = 600000000; fail_reads = 32; timer.cb(&timer);
    assert(events == 6 && battery_get_percent() == 60);
    now = 605000000; adc_mv = 2100; timer.cb(&timer);
    assert(events == 7 && battery_get_percent() == 100);
    now = 905000000; adc_mv = 2400; timer.cb(&timer); // Implausible voltage preserves last valid sample.
    assert(events == 7 && battery_get_percent() == 100);

    lv_obj_t label = {0}, image = {0}, charge = {.hidden = true};
    g_status_bar.bat_lbl = &label; g_status_bar.bat_img = &image; g_status_bar.charge_lbl = &charge;
    refresh_battery();
    assert(strcmp(label.text, "100%") == 0 && image.src == &battery_full && !charge.hidden);
    unsigned lw = label_writes, iw = image_writes, fw = flag_writes;
    refresh_battery(); assert(lw == label_writes && iw == image_writes && fw == flag_writes);
    const int limits[] = {10,20,35,50,65,80,95};
    const void *icons[] = {&battery_0,&battery_1,&battery_2,&battery_3,&battery_4,&battery_5,&battery_6,&battery_full};
    for (unsigned i = 0; i < 7; ++i) {
        assert(get_battery_icon(limits[i] - 1) == icons[i]);
        assert(get_battery_icon(limits[i]) == icons[i + 1]);
    }
    s_battery_ctx.last_percent = -1; s_battery_ctx.charging_known = false;
    refresh_battery(); assert(strcmp(label.text, "--%") == 0 && charge.hidden);
    memset(&s_battery_ctx, 0, sizeof(s_battery_ctx)); s_battery_ctx.last_percent = -1;
    calibration_ok = false; battery_init();
    assert(deleted == 1 && battery_get_percent() == -1 && battery_is_charging());
    memset(&s_battery_ctx, 0, sizeof(s_battery_ctx)); s_battery_ctx.last_percent = -1;
    calibration_ok = true; timer_ok = false; battery_init();
    assert(!s_battery_ctx.initialized && !s_battery_ctx.adc && !s_battery_ctx.cali);
    timer_ok = true; battery_init(); assert(s_battery_ctx.initialized);
    adc_mv = 2000; port_value = 2; timer.cb(&timer); // Valid voltage; charger full, CHAG inactive.
    unsigned usb_events = events, usb_reads = reads;
    port_value = 3; timer.cb(&timer); // Unplug with no charge/percentage change.
    assert(events == usb_events + 1 && !last_event.usb_connected && last_event.usb_known);
    assert(!last_event.charging && reads == usb_reads);
    timer.cb(&timer); assert(events == usb_events + 1); // Identical snapshots stay silent.
    port_value = 2; timer.cb(&timer); // Cable presence alone is a recovery event.
    assert(events == usb_events + 2 && last_event.usb_connected && !last_event.charging);
    puts("PASS: V1.1 pins, sampling periods, charge polarity, events, error handling, icon boundaries and no redundant redraw");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-battery-") as temp:
    path = Path(temp)
    (path / "mock.h").write_text(mock, encoding="utf-8")
    for name in ["lvgl.h", "aw9523.h", "deepstoa_v1.h", "esp_log.h", "esp_timer.h",
                 "esp_adc/adc_oneshot.h", "esp_adc/adc_cali.h", "esp_adc/adc_cali_scheme.h"]:
        header = path / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "mock.h"\n', encoding="utf-8")
    source = path / "test.c"
    source.write_text(harness, encoding="utf-8")
    exe = path / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                    "-I", str(path), "-I", str(root / "system/services/battery"),
                    "-I", str(root / "system/events"), str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
