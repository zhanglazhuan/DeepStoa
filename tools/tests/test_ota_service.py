"""Run production OTA orchestration with deterministic worker/UI/boot mocks."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
core = (root / "system/services/ota/ota_transport.c").read_text(encoding="utf-8")


def function(signature):
    start = core.index(signature)
    end = core.index("{", start) + 1
    depth = 1
    while depth:
        depth += (core[end] == "{") - (core[end] == "}")
        end += 1
    return core[start:end]


mock = r'''
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <time.h>
#include <ctype.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_NO_MEM 2
#define ESP_ERR_OTA_VALIDATE_FAILED 3
#define ESP_ERR_INVALID_SIZE 4
#define ESP_ERR_TIMEOUT 5
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define CONFIG_DEEPSTOA_OTA_MANIFEST_URL "https://github.com/owner/repo/releases/latest/download/manifest.json"
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define ESP_MAC_WIFI_STA 0
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffU
#define pdMS_TO_TICKS(ms) (ms)
typedef struct fake_queue *QueueHandle_t;
typedef struct lv_timer_t { void (*cb)(struct lv_timer_t *); } lv_timer_t;
typedef struct { char version[32], project_name[32]; } esp_app_desc_t;
typedef struct { const char *label; } esp_partition_t;
typedef enum { ESP_OTA_IMG_VALID, ESP_OTA_IMG_PENDING_VERIFY } esp_ota_img_states_t;
typedef int nvs_handle_t;
#define NVS_READWRITE 1
const char *esp_err_to_name(esp_err_t);
const esp_app_desc_t *esp_app_get_description(void);
const esp_partition_t *esp_ota_get_running_partition(void);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);
esp_err_t esp_read_mac(uint8_t *, int);
void esp_restart(void);
bool heap_caps_check_integrity_all(bool);
esp_err_t nvs_open(const char *, int, nvs_handle_t *);
void nvs_close(nvs_handle_t);
int64_t esp_timer_get_time(void);
void flash_store_init(void);
bool flash_get_blob(const char *, const char *, void *, size_t);
bool flash_set_blob(const char *, const char *, const void *, size_t);
int flash_get_str(const char *, const char *, char *, size_t, const char *);
void flash_set_str(const char *, const char *, const char *);
bool wifi_is_connected(void);
int battery_get_percent(void);
bool battery_is_charging(void);
bool battery_charging_is_known(void);
QueueHandle_t xQueueCreate(unsigned, unsigned);
int xQueueReceive(QueueHandle_t, void *, unsigned);
int xQueueSend(QueueHandle_t, const void *, unsigned);
void vQueueDelete(QueueHandle_t);
int xTaskCreate(void (*)(void *), const char *, unsigned, void *, unsigned, void *);
void vTaskDelay(unsigned);
void vTaskDelete(void *);
lv_timer_t *lv_timer_create(void (*)(lv_timer_t *), unsigned, void *);
time_t fake_time(time_t *);
#define time fake_time
'''
harness = r'''
#include "ota.c"
static bool worker_thread, wifi=true, charging, charge_known=true, task_ok=true, heap_ok=true, nvs_ok=true;
static int percent=88;
static int64_t uptime;
static time_t epoch=1800000000;
static unsigned confirms, rejects, callbacks, reboots, transport_calls;
static esp_err_t fetch_result=ESP_OK, install_result=ESP_OK;
static void (*task_entry)(void *);
static void *task_arg;
static lv_timer_t timer;
static struct fake_queue { void *item; } queue;
static esp_app_desc_t app={"0.1.0","DeepStoa"};
static esp_partition_t partition={"ota_0"};
static esp_ota_img_states_t boot_state=ESP_OTA_IMG_VALID;
static ota_update_info_t next={.version="0.2.0",.url="https://github.com/o/r/DeepStoa.bin",.size=512,.min_battery=30};
const char *esp_err_to_name(esp_err_t e) { (void)e;return "error"; }
const esp_app_desc_t *esp_app_get_description(void) { return &app; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &partition; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p,esp_ota_img_states_t *s)
{ assert(p==&partition);*s=boot_state;return ESP_OK; }
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{ assert(!worker_thread && s_ota_ctx.system_ready);++confirms;boot_state=ESP_OTA_IMG_VALID;return ESP_OK; }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) { ++rejects;return ESP_FAIL; }
esp_err_t esp_read_mac(uint8_t *mac,int type) { (void)type;memset(mac,0x11,6);return ESP_OK; }
void esp_restart(void) { assert(!worker_thread);++reboots; }
bool heap_caps_check_integrity_all(bool detail) { (void)detail;return heap_ok; }
esp_err_t nvs_open(const char *ns,int mode,nvs_handle_t *out)
{ (void)ns;(void)mode;*out=1;return nvs_ok?ESP_OK:ESP_FAIL; }
void nvs_close(nvs_handle_t h) { (void)h; }
int64_t esp_timer_get_time(void) { return uptime; }
void flash_store_init(void) { assert(!worker_thread); }
bool flash_get_blob(const char *ns,const char *key,void *out,size_t size)
{ (void)ns;(void)key;memset(out,0,size);return false; }
bool flash_set_blob(const char *ns,const char *key,const void *data,size_t size)
{ (void)ns;(void)key;(void)data;(void)size;assert(!worker_thread);return true; }
int flash_get_str(const char *ns,const char *key,char *out,size_t size,const char *def)
{ (void)ns;(void)key;snprintf(out,size,"%s",def);return (int)strlen(out); }
void flash_set_str(const char *ns,const char *key,const char *text) { (void)ns;(void)key;(void)text; }
bool wifi_is_connected(void) { return wifi; }
int battery_get_percent(void) { assert(!worker_thread);return percent; }
bool battery_is_charging(void) { return charging; }
bool battery_charging_is_known(void) { return charge_known; }
QueueHandle_t xQueueCreate(unsigned count,unsigned size) { assert(count==1&&size==sizeof(void *));return &queue; }
int xQueueReceive(QueueHandle_t q,void *out,unsigned wait)
{ (void)wait;assert(!worker_thread);if(!q->item)return pdFALSE;*(void **)out=q->item;q->item=NULL;return pdTRUE; }
int xQueueSend(QueueHandle_t q,const void *item,unsigned wait)
{ (void)wait;assert(worker_thread&&!q->item);q->item=*(void *const *)item;return pdTRUE; }
void vQueueDelete(QueueHandle_t q) { q->item=NULL; }
int xTaskCreate(void (*fn)(void *),const char *name,unsigned stack,void *arg,unsigned priority,void *handle)
{ (void)name;(void)priority;(void)handle;assert(!worker_thread&&stack>=8192);
  if(!task_ok) { return 0; }
  task_entry=fn;task_arg=arg;return pdPASS; }
void vTaskDelay(unsigned ticks) { uptime+=(int64_t)ticks*1000; }
void vTaskDelete(void *arg) { (void)arg;assert(worker_thread); }
lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *),unsigned ms,void *arg)
{ (void)arg;assert(!worker_thread&&ms==100);timer.cb=cb;return &timer; }
time_t fake_time(time_t *out) { if(out)*out=epoch;return epoch; }
esp_err_t ota_transport_manifest_fetch(const char *url,ota_transport_manifest_t *out)
{ assert(worker_thread&&strncmp(url,"https://",8)==0);*out=next;return fetch_result; }
esp_err_t ota_transport_download(const ota_transport_manifest_t *info,ota_transport_progress_cb_t cb,void *arg)
{ assert(worker_thread&&info->size==512);++transport_calls;cb(50,false,arg);cb(95,true,arg);
  if(install_result==ESP_OK) { cb(100,true,arg); }
  return install_result; }
''' + function("bool ota_transport_version_parse(") + "\n" + function("int ota_transport_version_compare(") + r'''
static void checked(ota_check_result_t result,const ota_update_info_t *info,void *arg)
{ assert(!worker_thread&&result==OTA_CHECK_UPDATE_AVAILABLE&&info&&arg==(void *)1);++callbacks; }
static void run_worker(void)
{ assert(task_entry);void (*fn)(void *)=task_entry;task_entry=NULL;worker_thread=true;fn(task_arg);worker_thread=false; }
static void reset(esp_ota_img_states_t state)
{ assert(!s_ota_ctx.active);memset(&s_ota_ctx,0,sizeof(s_ota_ctx));queue.item=NULL;boot_state=state;
  uptime=0;confirms=rejects=0;heap_ok=nvs_ok=task_ok=wifi=true;percent=88;charging=false;charge_known=true;
  install_result=fetch_result=ESP_OK;ota_init(); }
int main(void) {
    reset(ESP_OTA_IMG_VALID);ota_mark_system_ready();assert(!confirms);
    assert(!ota_check_async("http://example.com/manifest.json",checked,(void *)1));
    assert(ota_check_async(NULL,checked,(void *)1)&&ota_get_state()==OTA_CHECKING);
    assert(!ota_check_async(NULL,checked,(void *)1)&&ota_get_state()==OTA_CHECKING);
    run_worker();assert(!callbacks&&ota_get_state()==OTA_CHECKING);timer.cb(&timer);
    assert(callbacks==1&&ota_get_pending()&&ota_get_state()==OTA_IDLE);
    timer.cb(&timer);assert(callbacks==1);
    assert(ota_check_async(NULL,checked,(void *)1));run_worker();ota_cancel_check_callback((void *)1);timer.cb(&timer);
    assert(callbacks==1&&ota_get_pending());
    percent=20;assert(!ota_install_async(&next)&&ota_get_state()==OTA_FAILED);
    percent=-1;assert(!ota_install_async(&next));
    charging=true;assert(ota_install_async(&next));run_worker();
    assert(ota_get_state()==OTA_VERIFYING&&ota_get_progress()==100);timer.cb(&timer);
    assert(ota_get_state()==OTA_READY&&ota_get_pending());
    assert(!ota_install_async(&next)&&ota_get_state()==OTA_READY);
    assert(!ota_check_async(NULL,NULL,NULL)&&ota_get_state()==OTA_READY);
    ota_clear_pending();assert(ota_get_pending());ota_apply_and_reboot();assert(reboots==1);
    reset(ESP_OTA_IMG_VALID);task_ok=false;assert(!ota_install_async(&next)&&ota_get_state()==OTA_FAILED);
    task_ok=true;assert(ota_install_async(&next));wifi=false;run_worker();timer.cb(&timer);
    assert(ota_get_state()==OTA_FAILED&&strstr(ota_get_error(),"Wi-Fi"));
    wifi=true;install_result=ESP_ERR_INVALID_SIZE;assert(ota_install_async(&next));run_worker();timer.cb(&timer);
    assert(ota_get_state()==OTA_FAILED&&strstr(ota_get_error(),"size"));
    install_result=ESP_ERR_TIMEOUT;assert(ota_install_async(&next));run_worker();timer.cb(&timer);
    assert(ota_get_state()==OTA_FAILED&&strstr(ota_get_error(),"stalled"));
    install_result=ESP_OK;assert(ota_install_async(&next));run_worker();timer.cb(&timer);assert(ota_get_state()==OTA_READY);
    reset(ESP_OTA_IMG_PENDING_VERIFY);uptime=30000000;timer.cb(&timer);assert(!confirms);
    assert(!ota_install_async(&next));ota_mark_system_ready();uptime+=14000000;timer.cb(&timer);assert(!confirms);
    uptime+=1000000;timer.cb(&timer);assert(confirms==1&&!s_ota_ctx.boot_pending);timer.cb(&timer);assert(confirms==1);
    reset(ESP_OTA_IMG_PENDING_VERIFY);ota_mark_system_ready();heap_ok=false;uptime=15000000;timer.cb(&timer);
    assert(rejects==1&&!confirms);
    reset(ESP_OTA_IMG_PENDING_VERIFY);ota_mark_system_ready();nvs_ok=false;uptime=15000000;timer.cb(&timer);
    assert(rejects==1&&!confirms);
    puts("PASS: queued UI delivery, callback cancellation, battery gate, retries, READY persistence and delayed startup confirmation/rollback");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-ota-service-") as temp:
    path = Path(temp)
    (path / "mock.h").write_text(mock, encoding="utf-8")
    for name in ["sdkconfig.h", "esp_err.h", "esp_app_desc.h", "esp_heap_caps.h", "esp_log.h",
                 "esp_mac.h", "esp_ota_ops.h", "esp_system.h", "esp_timer.h", "lvgl.h", "nvs.h",
                 "flash_store.h", "wifi_manager.h", "battery.h", "freertos/FreeRTOS.h",
                 "freertos/queue.h", "freertos/task.h"]:
        header = path / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "mock.h"\n', encoding="utf-8")
    source = path / "test.c"
    source.write_text(harness, encoding="utf-8")
    exe = path / "test.exe"
    subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                    "-I", str(path), "-I", str(root / "system/services/ota"),
                    str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
