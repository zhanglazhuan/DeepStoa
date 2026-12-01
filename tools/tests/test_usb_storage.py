"""Test production USB ownership transitions without USB/SD hardware."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
mock = r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 1
#define ESP_ERR_INVALID_STATE 2
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define AW9523_GET_PORT(p) ((p)>>3)
#define AW9523_GET_BIT(p) ((p)&7)
#define DEEPV1_AW_PIN_USB_DETECT 8
typedef enum {OTA_IDLE,OTA_CHECKING,OTA_DOWNLOADING,OTA_VERIFYING,OTA_READY,OTA_FAILED} ota_state_t;
typedef int esp_partition_t;
typedef int esp_ota_img_states_t;
#define ESP_OTA_IMG_PENDING_VERIFY 1
const char *esp_err_to_name(esp_err_t);
esp_err_t sd_access_guard_init(void);
void sd_access_guard_block(bool);
bool sd_access_guard_idle(void);
bool fs_control_is_mounted(void);
esp_err_t fs_control_init(void);
esp_err_t fs_control_unmount(void);
void audio_service_stop(void);
void log_system_shutdown(void);
ota_state_t ota_get_state(void);
int64_t esp_timer_get_time(void);
esp_err_t aw9523_read_port_checked(uint8_t,uint8_t *);
void esp_restart(void);
const esp_partition_t *esp_ota_get_running_partition(void);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *,esp_ota_img_states_t *);
'''
harness = r'''
#include "usb_storage.c"
#include <string.h>
static bool mounted, blocked, idle, port_ok, stop_busy, host;
static esp_err_t mount_result, unmount_result, start_result;
static int power, trial, starts, stops, reboots, unmounts, preparations;
static int64_t now;
static ota_state_t ota_state;
const char *esp_err_to_name(esp_err_t e) {(void)e;return "mock";}
esp_err_t sd_access_guard_init(void) {return ESP_OK;}
void sd_access_guard_block(bool b) {blocked=b;}
bool sd_access_guard_idle(void) {return idle;}
bool fs_control_is_mounted(void) {return mounted;}
esp_err_t fs_control_init(void) {if(mount_result==ESP_OK)mounted=true;return mount_result;}
esp_err_t fs_control_unmount(void) {assert(blocked&&idle);++unmounts;mounted=false;return unmount_result;}
void audio_service_stop(void) {assert(!blocked);++preparations;}
void log_system_shutdown(void) {assert(!blocked);++preparations;}
ota_state_t ota_get_state(void) {return ota_state;}
const esp_partition_t *esp_ota_get_running_partition(void) {static int part;return &part;}
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p,esp_ota_img_states_t *s) {(void)p;*s=trial;return ESP_OK;}
int64_t esp_timer_get_time(void) {return now;}
esp_err_t aw9523_read_port_checked(uint8_t p,uint8_t *v) {assert(p==1);*v=power?0:1;return port_ok?ESP_OK:ESP_FAIL;}
esp_err_t usb_disk_start(void) {assert(blocked&&idle&&!mounted);++starts;return start_result;}
bool usb_disk_enumerated(void) {return host;}
esp_err_t usb_disk_prepare_restart(void) {assert(blocked&&!mounted);++stops;return stop_busy?ESP_ERR_INVALID_STATE:ESP_OK;}
void esp_restart(void) {assert(blocked&&!mounted);++reboots;}
static void tick(int64_t delta) {now+=delta;usb_storage_process();}
static void reset(void) {
 memset(&s_usb_storage_ctx,0,sizeof(s_usb_storage_ctx));
 s_usb_storage_ctx.usb=s_usb_storage_ctx.candidate=-1;
 mounted=idle=port_ok=true;power=1;blocked=stop_busy=host=false;
 mount_result=unmount_result=start_result=ESP_OK;starts=stops=reboots=unmounts=preparations=trial=0;
 now=0;ota_state=OTA_IDLE;assert(usb_storage_init()==ESP_OK);
 usb_storage_process();tick(200000);assert(usb_storage_connected()&&!starts&&!blocked);
}
int main(void) {
 reset();assert(usb_storage_prepare_shutdown()==ESP_OK&&!stops);
 assert(usb_storage_enable()==ESP_OK);tick(300000);stop_busy=true;
 assert(usb_storage_prepare_shutdown()==ESP_ERR_INVALID_STATE&&blocked&&!reboots);
 stop_busy=false;assert(usb_storage_prepare_shutdown()==ESP_OK&&stops==2&&!reboots);
 assert(usb_storage_state()==USB_STORAGE_LOCAL&&!mounted&&blocked);
 reset();assert(usb_storage_state()==USB_STORAGE_LOCAL); // Plugging in never exports automatically.
 assert(usb_storage_enable()==ESP_OK&&blocked&&preparations==2);
 idle=false;tick(300000);assert(!starts&&mounted);idle=true;
 tick(100000);assert(starts==1&&!mounted&&usb_storage_state()==USB_STORAGE_ACTIVE);
 host=true;assert(usb_storage_enumerated());
 port_ok=false;tick(200000);assert(!reboots&&usb_storage_state()==USB_STORAGE_ACTIVE);
 stop_busy=true;usb_storage_disable();tick(100000);assert(!reboots&&stops==1&&blocked);
 stop_busy=false;tick(100000);assert(reboots==1&&stops==2);
 reset();assert(usb_storage_enable()==ESP_OK);tick(300000);
 power=0;tick(100000);assert(!reboots);tick(200000);assert(reboots==1); // Confirmed unplug.
 reset();assert(usb_storage_enable()==ESP_OK);tick(300000);stop_busy=true;
 power=0;tick(100000);tick(200000);
 assert(usb_storage_state()==USB_STORAGE_STOPPING&&!reboots&&blocked&&stops==1);
 power=1;tick(100000);assert(!reboots&&usb_storage_state()==USB_STORAGE_STOPPING);
 stop_busy=false;tick(100000);assert(reboots==1&&!mounted); // Replug cannot cancel shutdown or remount early.
 reset();assert(usb_storage_enable()==ESP_OK);idle=false;tick(5100000);
 assert(!starts&&!blocked&&mounted&&usb_storage_state()==USB_STORAGE_ERROR);
 reset();assert(usb_storage_enable()==ESP_OK);power=0;tick(100000);tick(200000);
 assert(!starts&&!blocked&&mounted&&usb_storage_state()==USB_STORAGE_ERROR);
 reset();start_result=ESP_FAIL;assert(usb_storage_enable()==ESP_OK);tick(300000);
 assert(!blocked&&mounted&&usb_storage_state()==USB_STORAGE_ERROR);
 reset();start_result=mount_result=ESP_FAIL;assert(usb_storage_enable()==ESP_OK);tick(300000);
 assert(blocked&&!mounted&&usb_storage_state()==USB_STORAGE_ERROR);
 reset();ota_state=OTA_READY;assert(usb_storage_enable()!=ESP_OK&&!blocked&&!preparations);
 ota_state=OTA_IDLE;trial=ESP_OTA_IMG_PENDING_VERIFY;
 assert(usb_storage_enable()!=ESP_OK&&!blocked&&!preparations);
 puts("PASS: manual-only export, handle drain, failed setup/remount, I2C unknown, unplug, deferred writes and restart, OTA exclusion");
}
'''
with tempfile.TemporaryDirectory(prefix="deepstoa-usb-service-") as temp:
    temp = Path(temp)
    (temp / "mock.h").write_text(mock, encoding="utf-8")
    for name in ["esp_err.h", "sd_access_guard.h", "fs_control.h", "audio_service.h",
                 "log_system.h", "ota.h", "aw9523.h", "deepstoa_v1.h", "esp_timer.h",
                 "esp_system.h", "esp_log.h", "esp_ota_ops.h"]:
        (temp / name).write_text('#include "mock.h"\n', encoding="ascii")
    for name in ["usb_storage.c", "usb_storage.h", "usb_disk.h"]:
        (temp / name).write_bytes((root / "system/services/usb_storage" / name).read_bytes())
    (temp / "test.c").write_text(harness, encoding="utf-8")
    exe = temp / "test.exe"
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                    "-I", str(temp), str(temp / "test.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
