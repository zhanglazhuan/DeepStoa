"""Exercise real lockscreen, touch suspend/resume and interrupt key in both builds."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
ft = (root / "drivers/ft6336/ft6336.c").read_text(encoding="utf-8")
ft_sleep = ft[ft.index("esp_err_t ft6336_sleep("):]
registers = "\n".join(re.findall(r"^#define FT6336_REG_(?:POWER_MODE|THRESHOLD).*", ft, re.M))
mock = r'''
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#ifdef _WIN32
static struct tm *host_localtime_r(const time_t *value,struct tm *out) {*out=*localtime(value);return out;}
#define localtime_r host_localtime_r
#endif
#include "image_loader.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 1
#define ESP_ERR_NO_MEM 2
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
typedef int gpio_num_t;
typedef int spi_host_device_t;
#define SPI2_HOST 2
#define GPIO_NUM_NC (-1)
#define GPIO_MODE_INPUT 1
#define GPIO_PULLUP_ENABLE 1
#define GPIO_PULLUP_DISABLE 0
#define GPIO_PULLDOWN_DISABLE 0
#define GPIO_INTR_DISABLE 0
#define GPIO_INTR_ANYEDGE 3
typedef struct {uint64_t pin_bit_mask;int mode,pull_up_en,pull_down_en,intr_type;} gpio_config_t;
typedef int BaseType_t;
typedef unsigned TickType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(x) (x)
#define tskIDLE_PRIORITY 0
#define portYIELD_FROM_ISR() ((void)0)
static int64_t now;
typedef struct soft_timer {void (*cb)(struct soft_timer *);bool active;int64_t due;} *TimerHandle_t;
static TimerHandle_t xTimerCreate(const char *name,unsigned ms,bool repeat,void *id,void (*cb)(TimerHandle_t)) {
 (void)name;(void)id;assert(ms==50&&!repeat);TimerHandle_t t=calloc(1,sizeof(*t));t->cb=cb;return t;
}
static void xTimerResetFromISR(TimerHandle_t t,BaseType_t *woken) {t->active=true;t->due=now+50000;*woken=0;}
static void xTimerDelete(TimerHandle_t t,unsigned wait) {(void)wait;free(t);}
typedef struct {size_t bytes;bool full;void *item;} *QueueHandle_t;
static QueueHandle_t xQueueCreate(unsigned count,size_t bytes) {assert(count==1);QueueHandle_t q=calloc(1,sizeof(*q));q->bytes=bytes;q->item=malloc(bytes);return q;}
static int xQueueReceive(QueueHandle_t q,void *out,unsigned wait) {(void)wait;if(!q->full)return 0;memcpy(out,q->item,q->bytes);q->full=false;return 1;}
static int xQueueOverwrite(QueueHandle_t q,const void *item) {memcpy(q->item,item,q->bytes);q->full=true;return 1;}
static int xQueueSend(QueueHandle_t q,const void *item,unsigned wait) {(void)wait;return xQueueOverwrite(q,item);}
static void vQueueDelete(QueueHandle_t q) {free(q->item);free(q);}
static int xTaskCreate(void (*task)(void *),const char *name,unsigned stack,void *arg,int prio,void *handle) {(void)task;(void)name;(void)stack;(void)arg;(void)prio;(void)handle;return 1;}
static void vTaskDelete(void *task) {(void)task;}
static void vTaskDelay(unsigned ms) {now+=(int64_t)ms*1000;}
static int64_t esp_timer_get_time(void) {return now;}
static unsigned raw_key=1,gpio_reads,irq_installs;
static void (*gpio_irq)(void *);
static int gpio_config(const gpio_config_t *cfg) {assert(cfg->pin_bit_mask==(1ULL<<(CONFIG_DEEPSTOA_WAKE_USE_BOOT?0:47)));assert(cfg->pull_up_en==CONFIG_DEEPSTOA_WAKE_USE_BOOT);return 0;}
static int gpio_get_level(int pin) {assert(pin==(CONFIG_DEEPSTOA_WAKE_USE_BOOT?0:47));++gpio_reads;return raw_key;}
static int gpio_install_isr_service(int flags) {(void)flags;++irq_installs;return 0;}
static int gpio_isr_handler_add(int pin,void (*cb)(void *),void *arg) {(void)pin;(void)arg;gpio_irq=cb;return 0;}
static void gpio_isr_handler_remove(int pin) {(void)pin;}
static int gpio_set_intr_type(int pin,int mode) {(void)pin;assert(mode==GPIO_INTR_ANYEDGE);return 0;}
static const char *esp_err_to_name(int err) {(void)err;return "mock";}
typedef struct lv_timer_t {bool paused;void (*cb)(struct lv_timer_t *);} lv_timer_t;
typedef struct {int32_t x,y;} lv_point_t;
typedef struct {lv_point_t point;int state;} lv_indev_data_t;
typedef struct {bool enabled,wait_release;int state;lv_timer_t timer;} lv_indev_t;
typedef int lv_group_t;
typedef struct lv_obj_t {struct lv_obj_t *parent;bool hidden,deleted;char text[512];} lv_obj_t;
static lv_obj_t top;
static lv_indev_t input;
static lv_group_t group;
#define LV_INDEV_STATE_RELEASED 0
#define LV_INDEV_STATE_PRESSED 1
#define LV_INDEV_TYPE_POINTER 1
#define LV_OBJ_FLAG_HIDDEN 1
#define LV_OBJ_FLAG_CLICKABLE 2
#define LV_OBJ_FLAG_SCROLLABLE 3
#define LV_TEXT_ALIGN_CENTER 0
#define LV_PCT(x) (x)
#define LV_OPA_COVER 255
#define LV_FONT_NORMAL NULL
#define LV_IMAGE_HEADER_MAGIC 1
#define LV_COLOR_FORMAT_L8 1
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
#define EPD_ORIENT_LANDSCAPE 1
#define EPD_ORIENT_PORTRAIT_INVERTED 2
#define EPD_ORIENT_LANDSCAPE_INVERTED 3
#define LCD_H_RES 480
#define LCD_V_RES 800
#define FT6336_EVENT_UP 1
typedef struct {unsigned x,y,event;} ft_point_t;
typedef struct {unsigned count;ft_point_t points[2];} ft6336_touch_data_t;
static bool chip_sleep,fail_i2c,broken_reset,finger,blocked;
static unsigned reads,resets,writes,register_log[256],value_log[256];
static void *s_i2c_dev=(void *)1;
static int ft6336_write_reg(uint8_t reg,uint8_t value) {
 if(fail_i2c||chip_sleep)return ESP_FAIL;
 assert(writes<256);register_log[writes]=reg;value_log[writes++]=value;
 if(reg==0xA5&&value==3)chip_sleep=true;
 return 0;
}
static int ft6336_read(ft6336_touch_data_t *out) {++reads;if(chip_sleep||fail_i2c)return ESP_FAIL;memset(out,0,sizeof(*out));out->count=finger;out->points[0]=(ft_point_t){20,30,0};return 0;}
static esp_err_t ft6336_sleep(bool enable);
static void *aw9523_get_i2c_bus(void) {return (void *)1;}
static void aw9523_set_pin(uint8_t pin,uint8_t level) {(void)pin;if(level){++resets;if(!broken_reset)chip_sleep=false;}}
static lv_indev_t *lv_indev_create(void) {input.enabled=true;return &input;}
static void lv_indev_set_type(lv_indev_t *i,int type) {(void)i;(void)type;}
static void lv_indev_set_read_cb(lv_indev_t *i,void (*cb)(lv_indev_t *,lv_indev_data_t *)) {(void)i;(void)cb;}
static void lv_indev_set_group(lv_indev_t *i,lv_group_t *g) {(void)i;(void)g;}
static lv_group_t *lv_group_create(void) {return &group;}
static void lv_group_set_default(lv_group_t *g) {(void)g;}
static void lv_indev_enable(lv_indev_t *i,bool enable) {i->enabled=enable;}
static void lv_indev_reset(lv_indev_t *i,void *obj) {(void)obj;i->state=0;i->wait_release=false;}
static void lv_indev_wait_release(lv_indev_t *i) {i->wait_release=true;}
static lv_timer_t *lv_indev_get_read_timer(lv_indev_t *i) {return &i->timer;}
static int lv_indev_get_state(lv_indev_t *i) {return i->state;}
static void lv_timer_pause(lv_timer_t *t) {t->paused=true;}
static void lv_timer_resume(lv_timer_t *t) {t->paused=false;}
static lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *),unsigned ms,void *data) {(void)ms;(void)data;lv_timer_t *t=calloc(1,sizeof(*t));t->cb=cb;return t;}
static unsigned inactivity;
static unsigned lv_display_get_inactive_time(void *display) {(void)display;return inactivity;}
static void lv_display_trigger_activity(void *display) {(void)display;inactivity=0;}
static lv_obj_t *lv_layer_top(void) {return &top;}
static lv_obj_t *lv_obj_create(lv_obj_t *parent) {lv_obj_t *o=calloc(1,sizeof(*o));o->parent=parent;return o;}
static lv_obj_t *lv_label_create(lv_obj_t *parent) {return lv_obj_create(parent);}
static lv_obj_t *lv_image_create(lv_obj_t *parent) {return lv_obj_create(parent);}
static void lv_obj_delete(lv_obj_t *o) {o->deleted=true;}
static void lv_label_set_text_fmt(lv_obj_t *o,const char *format,...) {va_list args;va_start(args,format);vsnprintf(o->text,sizeof(o->text),format,args);va_end(args);}
static void lv_obj_add_flag(lv_obj_t *o,int flag) {if(flag==LV_OBJ_FLAG_HIDDEN)o->hidden=true;}
static void lv_obj_remove_flag(lv_obj_t *o,int flag) {if(flag==LV_OBJ_FLAG_HIDDEN)o->hidden=false;}
#define lv_obj_remove_style_all(...) ((void)0)
#define lv_obj_set_size(...) ((void)0)
#define lv_obj_set_width(...) ((void)0)
#define lv_obj_set_style_bg_color(...) ((void)0)
#define lv_obj_set_style_bg_opa(...) ((void)0)
#define lv_obj_set_style_text_align(...) ((void)0)
#define lv_obj_set_style_text_color(...) ((void)0)
#define lv_obj_set_style_text_font(...) ((void)0)
#define lv_obj_center(...) ((void)0)
#define lv_image_set_src(...) ((void)0)
#define lv_image_cache_drop(...) ((void)0)
typedef struct {struct {unsigned magic,cf,w,h,stride;} header;unsigned data_size;const uint8_t *data;} lv_image_dsc_t;
static void epd_display_scene_changed(void) {}
static void epd_display_request_clean(void) {}
static unsigned epd_display_get_orientation(void) {return 0;}
static unsigned epd_display_control_get_horizontal_resolution(void) {return 480;}
static unsigned epd_display_control_get_vertical_resolution(void) {return 800;}
static bool sd_access_guard_is_blocked(void) {return blocked;}
static uint32_t esp_random(void) {return 0;}
static void *heap_caps_malloc(size_t bytes,int caps) {(void)caps;return malloc(bytes);}
static void *heap_caps_calloc(size_t n,size_t bytes,int caps) {(void)caps;return calloc(n,bytes);}
static bool time_service_get_format_24h(void) {return true;}
struct fdb_blob {void *data;size_t size;};
static void fdb_blob_make(struct fdb_blob *b,void *data,size_t size) {b->data=data;b->size=size;}
static size_t app_storage_get_blob(const char *app,const char *key,struct fdb_blob *b) {(void)app;(void)key;(void)b;return 0;}
image_loader_result_t image_loader_load_luma(const char *path,unsigned w,unsigned h,uint8_t *out,size_t bytes,image_loader_info_t *info,char *error,size_t error_bytes) {
 (void)path;(void)w;(void)h;(void)out;(void)bytes;(void)info;snprintf(error,error_bytes,"mock image unavailable");return IMAGE_LOADER_IO;
}
'''
harness = r'''
#include "wake_key.c"
#define TAG TOUCH_TAG
#include "touch_control.c"
#undef TAG
#define TAG LOCKSCREEN_TAG
#include "lockscreen.c"
#undef TAG
static void edge(int level) {raw_key=level;gpio_irq(NULL);}
static void settle(unsigned ms) {now+=(int64_t)ms*1000;if(s_wake_key_ctx.debounce->active&&now>=s_wake_key_ctx.debounce->due){s_wake_key_ctx.debounce->active=false;s_wake_key_ctx.debounce->cb(s_wake_key_ctx.debounce);}}
static void press(void) {edge(!DEEPSTOA_WAKE_KEY_LEVEL);settle(50);edge(DEEPSTOA_WAKE_KEY_LEVEL);settle(50);}
int main(void) {
 raw_key=!DEEPSTOA_WAKE_KEY_LEVEL;touch_control_init();assert(lockscreen_init()==ESP_OK);
 assert(irq_installs==1);lockscreen_init();assert(irq_installs==1);
 unsigned idle_gpio=gpio_reads;tick(NULL);tick(NULL);assert(gpio_reads==idle_gpio); // No hardware key polling.
 lockscreen_show();tick(NULL);assert(lockscreen_is_visible()&&s_touch_ctx.suspended&&chip_sleep);
 assert(!input.enabled&&input.timer.paused&&register_log[writes-1]==0xA5&&value_log[writes-1]==3);
 assert(strstr(s_lockscreen_ctx.label->text,DEEPSTOA_WAKE_KEY_HINT));
 lv_indev_data_t data={0};finger=true;unsigned before=reads;
 touch_read_cb(touch_indev,&data);tick(NULL);assert(reads==before&&lockscreen_is_visible()&&data.state==LV_INDEV_STATE_RELEASED);
 touch_control_set_modal(true);tick(NULL);assert(lockscreen_is_visible()&&!input.enabled); // Alerts never unlock.
 touch_control_set_modal(false);blocked=true;tick(NULL);assert(lockscreen_is_visible()&&!input.enabled);blocked=false;
 edge(DEEPSTOA_WAKE_KEY_LEVEL);settle(20);edge(!DEEPSTOA_WAKE_KEY_LEVEL);settle(50);tick(NULL);
 assert(lockscreen_is_visible()); // Bouncing press was not stable.
 press();tick(NULL);assert(!lockscreen_is_visible()&&input.enabled&&!input.timer.paused&&!chip_sleep);
 assert(resets==1&&input.wait_release); // Held finger cannot click through after wake.
 assert(register_log[writes-2]==0xA5&&value_log[writes-2]==0&&register_log[writes-1]==0x80&&value_log[writes-1]==30);

 /* A key held before lock, or a queued press from the previous generation,
  * must not open a newly locked device. */
 finger=false;input.state=LV_INDEV_STATE_RELEASED;lockscreen_show();tick(NULL); // key is still held
 settle(100);tick(NULL);assert(lockscreen_is_visible());
 press();wake_key_arm(false);wake_key_arm(true);tick(NULL);assert(lockscreen_is_visible());
 press();touch_control_set_modal(true);tick(NULL);assert(!lockscreen_is_visible()&&input.enabled); // BOOT enables modal buttons.
 touch_control_set_modal(false);

 raw_key=!DEEPSTOA_WAKE_KEY_LEVEL;lockscreen_show();tick(NULL);broken_reset=true;press();tick(NULL);
 assert(lockscreen_is_visible()&&!input.enabled&&s_touch_ctx.suspended); // Failed restore stays locked.
 broken_reset=false;press();tick(NULL);assert(!lockscreen_is_visible()&&input.enabled);
 inactivity=5*60000;lockscreen_set_idle_minutes(5);tick(NULL);assert(lockscreen_is_visible()&&!input.enabled);
 press();tick(NULL);assert(!lockscreen_is_visible());

 strcpy(s_lockscreen_ctx.config.lock_screen_type,"Slideshow");raw_key=!DEEPSTOA_WAKE_KEY_LEVEL;lockscreen_show();tick(NULL);
 assert(s_lockscreen_ctx.busy&&s_lockscreen_ctx.results&&chip_sleep);unsigned sleeping_resets=resets;
 image_result_t image={.generation=s_lockscreen_ctx.generation,.width=480,.height=800,.pixels=calloc(480,800)};
 strcpy(image.name,"slide.png");xQueueSend(s_lockscreen_ctx.results,&image,0);tick(NULL);
 assert(s_lockscreen_ctx.image&&chip_sleep&&!input.enabled&&resets==sleeping_resets); // Image arrival never wakes touch.
 strcpy(s_lockscreen_ctx.config.lock_screen_type,"Datetime");tick(NULL);assert(chip_sleep&&!input.enabled);
 press();tick(NULL);assert(!lockscreen_is_visible()&&input.enabled);
 raw_key=!DEEPSTOA_WAKE_KEY_LEVEL;fail_i2c=true;lockscreen_show();tick(NULL);
 assert(lockscreen_is_visible()&&!chip_sleep&&!input.enabled&&s_touch_ctx.suspended); // Software gate survives an I2C sleep failure.
 before=reads;touch_read_cb(touch_indev,&data);assert(reads==before);
 fail_i2c=false;press();tick(NULL);assert(!lockscreen_is_visible()&&input.enabled);
 puts("PASS: GPIO interrupt/debounce queue, held/stale key rejection, locked touch/I2C suspension, BOOT-only restore, modal/USB exclusion, restore failure, slideshow/clock and idle entry");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-lock-wake-") as temp:
    work = Path(temp)
    (work / "mock.h").write_text(mock, encoding="utf-8")
    for name in ["esp_err.h", "lvgl.h", "esp_log.h", "esp_timer.h", "esp_heap_caps.h",
                 "esp_random.h", "driver/gpio.h", "freertos/FreeRTOS.h", "freertos/task.h",
                 "freertos/queue.h", "freertos/timers.h", "hal/gpio_types.h", "hal/spi_types.h",
                 "ft6336.h", "aw9523.h", "display_control.h", "lv_theme_hardcore.h",
                 "app_storage.h", "sd_access_guard.h", "time_service.h",
                 "src/misc/cache/instance/lv_image_cache.h"]:
        path = work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#include "mock.h"\n', encoding="utf-8")
    gpio = "\n".join(f"#define GPIO_NUM_{i} {i}" for i in range(49))
    (work / "sdkconfig.h").write_text(gpio, encoding="utf-8")
    for name, source in [("wake_key.c", "system/controller/wake_key.c"),
                         ("touch_control.c", "system/controller/touch_control.c"),
                         ("lockscreen.c", "system/services/lockscreen/lockscreen.c")]:
        (work / name).write_text((root / source).read_text(encoding="utf-8"), encoding="utf-8")
    (work / "test.c").write_text('#include "mock.h"\n' + registers + "\n" + ft_sleep + harness, encoding="utf-8")
    exe = work / "test.exe"
    for boot in (1, 0):
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-Wno-sign-compare", f"-DCONFIG_DEEPSTOA_WAKE_USE_BOOT={boot}",
                        "-I", str(work), "-I", str(root / "system/controller"),
                        "-I", str(root / "system/services/lockscreen"), "-I", str(root / "boards/esp32s3"),
                        "-I", str(root / "components/image_loader/include"), str(work / "test.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
