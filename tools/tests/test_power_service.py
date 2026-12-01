"""Run production power policy/coordinator and bottom sheet with boundary mocks.

Checks actual button events, persistence across boots, physical frame completion,
automatic shutdown, USB write drain and wake-source selection without hardware.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
mock = r'''
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <setjmp.h>
typedef int esp_err_t;
typedef int fdb_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 2
#define ESP_ERR_INVALID_STATE 3
#define FDB_NO_ERR 0
#define ESP_ERROR_CHECK(x) assert((x)==ESP_OK)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define DEEPV1_PIN_WAKEUP_MCU 8
#define DEEPV1_PIN_BOOT 0
#define DEEPV1_PIN_EN_POWER 17
#define DEEPV1_AW_PIN_AP_EN 14
#define DEEPV1_AW_PIN_EN_MOTOR 15
#define DEEPV1_AW_PIN_LCD_POWER 10
#define GPIO_MODE_INPUT 1
#define GPIO_PULLDOWN_ENABLE 1
#define GPIO_PULLUP_ENABLE 1
#define ESP_SLEEP_WAKEUP_ALL 0
#define ESP_EXT1_WAKEUP_ANY_HIGH 1
typedef struct {uint64_t pin_bit_mask;int mode,pull_down_en,pull_up_en;} gpio_config_t;
typedef struct lv_obj_t lv_obj_t;
typedef struct {lv_obj_t *target;void *data;} lv_event_t;
typedef void (*event_cb_t)(lv_event_t *);
struct lv_obj_t {
 lv_obj_t *parent;
 bool hidden,deleted;
 char text[256];
 struct {event_cb_t cb;int code;void *data;} events[8];
 int count;
};
typedef int lv_coord_t;
typedef int lv_image_dsc_t;
static const int lv_font_montserrat_14,lv_font_montserrat_24,lv_font_montserrat_32;
typedef int lv_indev_t;
static lv_indev_t *touch_indev;
typedef struct {uint32_t submitted,presented;bool in_flight;} epd_display_stats_t;
static epd_display_stats_t frame;
static lv_obj_t system_layer,*last_button;
static int battery_pct=50,wake_level,ext_wakes,timer_wakes,sleeps,app_stops,audio_saves,audio_stops,unmounts,rails;
static int boot_level=1,boot_wakes;
static bool usb,modal,storage_idle=true,usb_drained=true,display_idle=true,capture_idle=true;
static char persistent[2]="0";
static int64_t now;
typedef struct lv_timer_t {
 void (*cb)(struct lv_timer_t *);
 unsigned period;
 int64_t last_run;
 bool paused,ready;
 struct lv_timer_t *next;
} lv_timer_t;
static lv_timer_t *timer_head;
static bool fail_timer,fail_sheet;
static lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *),unsigned period,void *data) {
 (void)data;if(fail_timer)return NULL;
 lv_timer_t *timer=calloc(1,sizeof(*timer));assert(timer);
 timer->cb=cb;timer->period=period;timer->last_run=now;timer->next=timer_head;timer_head=timer;return timer;
}
static void lv_timer_pause(lv_timer_t *timer) {timer->paused=true;}
static void lv_timer_resume(lv_timer_t *timer) {timer->paused=false;}
static void lv_timer_set_period(lv_timer_t *timer,unsigned period) {timer->period=period;}
static void lv_timer_reset(lv_timer_t *timer) {timer->last_run=now;timer->ready=false;}
static void lv_timer_ready(lv_timer_t *timer) {timer->ready=true;}
static lv_timer_t *lv_timer_get_next(lv_timer_t *timer) {return timer?timer->next:timer_head;}
static void *test_lv_malloc(size_t bytes) {return fail_sheet?NULL:malloc(bytes);}
static jmp_buf sleep_env;
static int g_kvdb;
static const char *fdb_kv_get(int *db,const char *key) {(void)db;(void)key;return persistent;}
static int fdb_kv_set(int *db,const char *key,const char *value) {(void)db;(void)key;strcpy(persistent,value);return 0;}
static int battery_get_percent(void) {return battery_pct;}
static bool battery_usb_is_connected(void) {return usb;}
static int64_t esp_timer_get_time(void) {return now;}
static void touch_control_set_modal(bool value) {modal=value;}
static void touch_control_set_power(bool value) {assert(!value);}
static void app_manager_delete(void) {++app_stops;}
static void audio_service_checkpoint(void) {++audio_saves;}
static void audio_service_deinit(void) {++audio_stops;}
static bool audio_capture_prepare_shutdown(void) {return capture_idle;}
static void log_system_shutdown(void) {}
static void sd_access_guard_block(bool block) {assert(block);}
static bool sd_access_guard_idle(void) {return storage_idle;}
static int fs_control_unmount(void) {++unmounts;return ESP_OK;}
static int usb_storage_prepare_shutdown(void) {return usb_drained?ESP_OK:ESP_FAIL;}
static int gpio_get_level(int pin) {assert(pin==8||pin==0);return pin==0?boot_level:wake_level;}
static int gpio_config(const gpio_config_t *cfg) {assert(cfg->pin_bit_mask==(1ULL<<8)||cfg->pin_bit_mask==1);return ESP_OK;}
static int rtc_gpio_deinit(int pin) {assert(pin==8||pin==0);return ESP_OK;}
static void gpio_set_level(int pin,int level) {assert(pin==17&&!level&&!frame.in_flight);++rails;}
static void gpio_hold_en(int pin) {assert(pin==17);}
static void gpio_hold_dis(int pin) {assert(pin==17);}
static void gpio_deep_sleep_hold_en(void) {}
static void gpio_deep_sleep_hold_dis(void) {}
static void aw9523_set_pin(int pin,int level) {(void)pin;assert(!level&&!frame.in_flight);}
static void esp_sleep_disable_wakeup_source(int source) {assert(source==ESP_SLEEP_WAKEUP_ALL);}
static int esp_sleep_enable_ext1_wakeup_io(uint64_t pins,int level) {assert(pins==(1ULL<<8)&&level==1);++ext_wakes;return ESP_OK;}
static int esp_sleep_enable_ext0_wakeup(int pin,int level) {assert(pin==0&&level==0&&boot_level);++boot_wakes;return ESP_OK;}
static int esp_sleep_enable_timer_wakeup(uint64_t delay) {assert(delay==300000000);++timer_wakes;return ESP_OK;}
static void esp_deep_sleep_start(void) {++sleeps;longjmp(sleep_env,1);}
static void lv_indev_enable(lv_indev_t *input,bool enable) {(void)input;assert(!enable);}
static void lv_display_trigger_activity(void *display) {(void)display;}
static void epd_display_scene_changed(void) {}
static void epd_display_request_clean(void) {}
static void epd_display_request_fast_sleep(void) {}
static bool epd_display_get_stats(epd_display_stats_t *stats) {*stats=frame;return true;}
static bool epd_display_is_idle(void) {return display_idle&&!frame.in_flight;}
static void display_control_deinit(void) {assert(!frame.in_flight);}
static void lv_refr_now(void *display) {(void)display;++frame.submitted;}
#define LV_PCT(x) (x)
#define LV_EVENT_CLICKED 1
#define LV_EVENT_DELETE 2
#define LV_OBJ_FLAG_HIDDEN 1
#define LV_OBJ_FLAG_CLICKABLE 2
#define LV_OBJ_FLAG_IGNORE_LAYOUT 3
#define LV_OBJ_FLAG_GESTURE_BUBBLE 4
#define LV_OBJ_FLAG_SCROLLABLE 5
#define LV_SIZE_CONTENT 0
#define LV_OPA_COVER 255
#define LV_OPA_TRANSP 0
#define LV_ALIGN_BOTTOM_MID 1
#define LV_FLEX_FLOW_COLUMN 1
#define LV_FLEX_FLOW_ROW 2
#define LV_FLEX_ALIGN_START 0
#define LV_FLEX_ALIGN_CENTER 1
#define LV_FLEX_ALIGN_SPACE_BETWEEN 2
#define LV_BORDER_SIDE_TOP 1
#define LV_BORDER_SIDE_BOTTOM 2
#define LV_LABEL_LONG_WRAP 1
#define LV_FONT_SMALL (&lv_font_montserrat_24)
#define LV_FONT_NORMAL (&lv_font_montserrat_32)
#define lv_malloc test_lv_malloc
#define lv_free free
#define lv_color_white() 0xffffff
#define lv_color_black() 0
#define lv_color_hex(x) (x)
#define lv_obj_set_size(...) ((void)0)
#define lv_obj_set_width(...) ((void)0)
#define lv_obj_set_height(...) ((void)0)
#define lv_obj_set_style_bg_color(...) ((void)0)
#define lv_obj_set_style_bg_opa(...) ((void)0)
#define lv_obj_set_style_border_width(...) ((void)0)
#define lv_obj_set_style_border_side(...) ((void)0)
#define lv_obj_set_style_shadow_width(...) ((void)0)
#define lv_obj_set_style_pad_all(...) ((void)0)
#define lv_obj_set_style_pad_row(...) ((void)0)
#define lv_obj_set_style_text_font(...) ((void)0)
#define lv_obj_set_style_text_color(...) ((void)0)
#define lv_obj_set_flex_flow(...) ((void)0)
#define lv_obj_set_flex_align(...) ((void)0)
#define lv_obj_align(...) ((void)0)
#define lv_obj_center(...) ((void)0)
#define lv_obj_remove_style_all(...) ((void)0)
#define lv_obj_move_foreground(...) ((void)0)
#define lv_obj_move_to_index(...) ((void)0)
#define lv_label_set_long_mode(...) ((void)0)
#define lv_image_set_src(...) ((void)0)
#define ui_style_set_btn_primary(...) ((void)0)
#define ui_style_set_btn_size_large(...) ((void)0)
static lv_obj_t *lv_obj_create(lv_obj_t *parent) {lv_obj_t *o=calloc(1,sizeof(*o));assert(o);o->parent=parent;return o;}
static lv_obj_t *lv_button_create(lv_obj_t *parent) {return last_button=lv_obj_create(parent);}
static lv_obj_t *lv_label_create(lv_obj_t *parent) {return lv_obj_create(parent);}
static lv_obj_t *lv_image_create(lv_obj_t *parent) {return lv_obj_create(parent);}
static lv_obj_t *lv_layer_sys(void) {return &system_layer;}
static lv_obj_t *lv_screen_active(void) {return &system_layer;}
static void lv_label_set_text(lv_obj_t *o,const char *text) {assert(strlen(text)<sizeof(o->text));strcpy(o->text,text);}
static void lv_obj_add_flag(lv_obj_t *o,int flag) {if(flag==LV_OBJ_FLAG_HIDDEN)o->hidden=true;}
static void lv_obj_remove_flag(lv_obj_t *o,int flag) {if(flag==LV_OBJ_FLAG_HIDDEN)o->hidden=false;}
#define lv_obj_clear_flag lv_obj_remove_flag
static void lv_obj_add_event_cb(lv_obj_t *o,event_cb_t cb,int code,void *data) {assert(o->count<8);int i=o->count++;o->events[i].cb=cb;o->events[i].code=code;o->events[i].data=data;}
static void send_event(lv_obj_t *o,int code) {for(int i=0;i<o->count;++i)if(o->events[i].code==code){lv_event_t e={o,o->events[i].data};o->events[i].cb(&e);}}
static void *lv_event_get_user_data(lv_event_t *e) {return e->data;}
static lv_obj_t *lv_event_get_target(lv_event_t *e) {return e->target;}
static lv_obj_t *lv_event_get_current_target(lv_event_t *e) {return e->target;}
static void lv_obj_delete(lv_obj_t *o) {o->deleted=true;send_event(o,LV_EVENT_DELETE);}
static void lv_obj_delete_async(lv_obj_t *o) {lv_obj_delete(o);}
'''
harness = r'''
#include "mock.h"
#include "app_event.c"
#include "sheet_under_test.c"
const lv_image_dsc_t ic_close=0;
#include "power_policy.c"
#include "power.c"
static unsigned action_callbacks,app_callbacks;
static void app_tick(lv_timer_t *timer) {(void)timer;++app_callbacks;}
static void run_timers(void) {
 for(lv_timer_t *timer=timer_head;timer;timer=timer->next) {
  if(timer->paused||(!timer->ready&&now-timer->last_run<(int64_t)timer->period*1000))continue;
  timer->last_run=now;timer->ready=false;
  if(timer==s_power_ctx.action_timer)++action_callbacks;
  timer->cb(timer);
 }
}
static void emit_battery(int pct,bool cable,bool known) {
 app_event_battery_t event={.percent=pct,.usb_connected=cable,.usb_known=known};
 /* Deliberately leave getters unchanged: runtime policy must use the event. */
 app_event_fire(APP_EVENT_BATTERY_CHANGED,&event);
}
static void reset_boot(int pct,bool cable,bool saved) {
 if(s_power_ctx.sheet)close_sheet();
 while(timer_head){lv_timer_t *next=timer_head->next;free(timer_head);timer_head=next;}
 memset(&s_power_ctx,0,sizeof(s_power_ctx));action_callbacks=app_callbacks=0;
 s_app_event_ctx.listener_count=0;memset(s_app_event_ctx.listeners,0,sizeof(s_app_event_ctx.listeners));
 frame=(epd_display_stats_t){0};battery_pct=pct;usb=cable;
 strcpy(persistent,saved?"1":"0");now=0;modal=false;wake_level=0;
 ext_wakes=timer_wakes=sleeps=app_stops=audio_saves=audio_stops=unmounts=rails=boot_wakes=0;boot_level=1;
 storage_idle=usb_drained=display_idle=capture_idle=true;
 fail_timer=fail_sheet=false;lv_timer_create(app_tick,10,NULL);
 power_prepare_boot();assert(power_init()==ESP_OK);
 assert(s_app_event_ctx.listener_count==1);power_init();assert(s_app_event_ctx.listener_count==1);
 app_event_register(on_battery_event);app_event_register(NULL);assert(s_app_event_ctx.listener_count==1); // Subscribe once.
}
static void commit_and_sleep(void) {
 frame.presented=frame.submitted;frame.in_flight=false;
 now+=100000;
 if(!setjmp(sleep_env)){run_timers();assert(!"expected deep sleep");}
 assert(sleeps==1&&rails==1);
}
int main(void) {
 lv_bottom_sheet_t *regular=lv_bottom_sheet_create(lv_layer_sys());
 lv_bottom_sheet_add_header(regular,"Regular sheet");assert(regular->dismissible&&!regular->close_button->hidden);
 lv_bottom_sheet_set_dismissible(regular,false);assert(regular->close_button->hidden);
 lv_bottom_sheet_set_dismissible(regular,true);assert(!regular->close_button->hidden);
 lv_obj_t *regular_overlay=regular->overlay;send_event(regular_overlay,LV_EVENT_CLICKED);assert(regular_overlay->deleted);
 reset_boot(11,false,false);assert(power_boot_allowed());power_mark_system_ready();
 now=1000000;run_timers();assert(!s_power_ctx.sheet&&!sleeps&&!action_callbacks&&s_power_ctx.action_timer->paused);
 app_event_fire(APP_EVENT_CLOCK_TICK,NULL);app_event_fire(APP_EVENT_BATTERY_CHANGED,NULL);
 assert(!s_power_ctx.sheet&&s_power_ctx.action_timer->paused); // Unrelated/null events do no work.
 emit_battery(10,false,true);assert(s_power_ctx.sheet&&modal&&!s_power_ctx.policy.locked&&s_power_ctx.action_timer->paused);
 assert(!s_power_ctx.sheet->dismissible&&s_power_ctx.sheet->close_button->hidden);
 lv_obj_t *overlay=s_power_ctx.sheet->overlay;send_event(overlay,LV_EVENT_CLICKED);
 assert(!overlay->deleted&&s_power_ctx.sheet); // Tap outside cannot acknowledge.
 send_event(last_button,LV_EVENT_CLICKED);assert(!s_power_ctx.sheet&&!modal&&!sleeps);
 emit_battery(9,false,true);assert(!s_power_ctx.sheet);
 emit_battery(11,false,true);emit_battery(10,false,true);assert(!s_power_ctx.sheet); // No threshold chatter.
 emit_battery(15,false,true);emit_battery(10,false,true);assert(s_power_ctx.sheet);
 now=0;emit_battery(5,false,true);assert(s_power_ctx.policy.locked&&s_power_ctx.sheet&&persistent[0]=='1');
 assert(!s_power_ctx.action_timer->paused&&s_power_ctx.action_timer->period==30000);
 assert(!s_power_ctx.sheet->dismissible&&s_power_ctx.sheet->close_button->hidden&&modal);
 assert(last_button->parent==s_power_ctx.sheet->content);
 now=20000000;emit_battery(5,true,true); // A cable event below recovery must not postpone shutdown.
 now=29999999;run_timers();assert(!s_power_ctx.prepared&&!sleeps&&!action_callbacks);
 now=30000000;run_timers();assert(s_power_ctx.prepared&&s_power_ctx.lock&&!s_power_ctx.sheet&&!sleeps);
 assert(action_callbacks==1&&s_power_ctx.action_timer->period==100); // One deadline callback, then drain polling only.
 assert(app_stops==1&&audio_saves==1&&audio_stops==1&&rails==0);
 unsigned ordinary_callbacks=app_callbacks;
 frame.in_flight=true;now+=25000000;run_timers();assert(!sleeps&&!rails); // Never cut live panel I/O.
 assert(app_callbacks==ordinary_callbacks); // Ordinary UI timers stay frozen while shutting down.
 frame.in_flight=false;frame.presented=frame.submitted;
 usb_drained=false;now+=100000;run_timers();assert(!sleeps); // Deferred USB writes must finish.
 usb_drained=true;capture_idle=false;now+=100000;run_timers();assert(!sleeps);
 capture_idle=true;commit_and_sleep();assert(ext_wakes==1&&!timer_wakes&&unmounts==1);

 reset_boot(40,false,false);power_mark_system_ready();emit_battery(4,false,true);
 send_event(last_button,LV_EVENT_CLICKED);assert(!s_power_ctx.prepared);run_timers();assert(s_power_ctx.prepared&&now==0); // Defer teardown out of the button callback.
 frame.presented=frame.submitted;storage_idle=false;now+=100000;run_timers();assert(!sleeps);
 storage_idle=true;wake_level=1;commit_and_sleep();assert(!ext_wakes&&timer_wakes==1); // No high-level wake storm.

 reset_boot(8,false,true);assert(!power_boot_allowed());
 assert(s_power_ctx.lock&&!s_power_ctx.sheet&&!app_stops&&!audio_stops); // Forced boot never starts apps/radios.
 commit_and_sleep();assert(persistent[0]=='1');
 assert(boot_wakes==CONFIG_DEEPSTOA_WAKE_USE_BOOT);
#if CONFIG_DEEPSTOA_WAKE_USE_BOOT
 reset_boot(8,false,true);boot_level=0;commit_and_sleep();assert(!boot_wakes&&timer_wakes==1); // Held BOOT never causes an immediate-wake storm.
#endif
 reset_boot(15,false,true);assert(!power_boot_allowed()); // Unloaded voltage rebound cannot unlock.
 reset_boot(-1,true,true);assert(!power_boot_allowed()); // Unknown ADC cannot unlock.
 reset_boot(9,true,true);assert(!power_boot_allowed()); // Cable alone cannot unlock.
 reset_boot(10,true,true);assert(power_boot_allowed()&&persistent[0]=='0'); // CHAG not required.
 reset_boot(5,true,false);assert(!power_boot_allowed()); // Below cutoff even on USB.
 reset_boot(-1,false,false);power_mark_system_ready();run_timers();assert(!s_power_ctx.sheet&&!s_power_ctx.policy.locked);

 reset_boot(30,false,false);power_mark_system_ready();emit_battery(5,false,true);
 emit_battery(9,true,true);assert(s_power_ctx.policy.locked&&s_power_ctx.sheet);
 emit_battery(10,false,true);assert(s_power_ctx.policy.locked&&s_power_ctx.sheet);
 emit_battery(10,true,false);assert(s_power_ctx.policy.locked&&s_power_ctx.sheet); // Unknown USB cannot recover.
 emit_battery(10,true,true);assert(!s_power_ctx.policy.locked&&!s_power_ctx.sheet&&!modal&&persistent[0]=='0');
 assert(s_power_ctx.action_timer->paused); // USB-only recovery cancels the pending deadline.
 now=60000000;run_timers();assert(!s_power_ctx.prepared&&!action_callbacks);

 reset_boot(8,false,false);fail_sheet=true;power_mark_system_ready();assert(!s_power_ctx.sheet&&!s_power_ctx.action_timer->paused);
 now=999999;run_timers();assert(!action_callbacks);fail_sheet=false;
 now=1000000;run_timers();assert(s_power_ctx.sheet&&s_power_ctx.action_timer->paused&&action_callbacks==1); // Bounded warning allocation retry.
 puts("PASS: event-only policy, paused idle timer, one-shot/cancelled deadline, required OK, persistent boot gate, physical frame/SD/USB drain and key/USB wake");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-power-") as temp:
    work = Path(temp)
    (work / "mock.h").write_text(mock, encoding="utf-8")
    for name in ["esp_err.h", "lvgl.h", "flash_control.h", "battery.h", "display_control.h",
                 "touch_control.h", "app_manager.h", "audio_service.h", "audio_capture.h", "log_system.h",
                 "sd_access_guard.h", "fs_control.h", "usb_storage.h", "aw9523.h",
                 "lv_ui_style_guide.h", "lv_theme_hardcore.h", "deepstoa_v1.h",
                 "deepstoa_wake.h",
                 "driver/gpio.h", "driver/rtc_io.h", "esp_sleep.h", "esp_timer.h",
                 "esp_log.h", "esp_system.h"]:
        header = work / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "mock.h"\n', encoding="utf-8")
    for name in ["power.c", "power_policy.c", "power.h", "power_policy.h"]:
        (work / name).write_text((root / "system/services/power" / name).read_text(encoding="utf-8"), encoding="utf-8")
    widgets = root / "system/uilv/widgets"
    sheet = (widgets / "lv_bottom_sheet.c").read_text(encoding="utf-8")
    (work / "sheet_under_test.c").write_text(sheet.replace('../theme/lv_theme_hardcore.h', 'lv_theme_hardcore.h'), encoding="utf-8")
    (work / "test.c").write_text(harness, encoding="utf-8")
    exe = work / "test.exe"
    for boot in (0, 1):
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-Wno-unused-parameter", f"-DCONFIG_DEEPSTOA_WAKE_USE_BOOT={boot}", "-I", str(work),
                        "-I", str(widgets), "-I", str(root / "system/events"), str(work / "test.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
