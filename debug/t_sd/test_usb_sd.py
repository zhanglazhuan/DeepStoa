"""Exercise the actual MSC ownership/cleanup and VBUS debounce code with mocks."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parent
mock = r'''
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_NO_MEM 2
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
typedef struct { int unused; } sdmmc_card_t;
typedef struct { int flags,slot; esp_err_t (*init)(void); } sdmmc_host_t;
typedef struct { int clk,cmd,d0,d1,d2,d3,width,flags; } sdmmc_slot_config_t;
esp_err_t host_init(void);
#define SDMMC_HOST_DEFAULT() ((sdmmc_host_t){.init=host_init})
#define SDMMC_SLOT_CONFIG_DEFAULT() ((sdmmc_slot_config_t){0})
#define SDMMC_HOST_FLAG_4BIT 4
#define SDMMC_SLOT_FLAG_INTERNAL_PULLUP 1
#define DEEPV1_PIN_SD_CLK 3
#define DEEPV1_PIN_SD_CMD 4
#define DEEPV1_PIN_SD_DAT0 2
#define DEEPV1_PIN_SD_DAT1 1
#define DEEPV1_PIN_SD_DAT2 6
#define DEEPV1_PIN_SD_DAT3 5
#define DEEPV1_AW_PIN_USB_DETECT 8
#define AW9523_GET_PORT(pin) ((pin)>>3)
#define AW9523_GET_BIT(pin) ((pin)&7)
#define TUSB_DESC_DEVICE 1
#define TUSB_CLASS_MISC 239
#define MISC_SUBCLASS_COMMON 2
#define MISC_PROTOCOL_IAD 1
#define CFG_TUD_ENDPOINT0_SIZE 64
#define TUD_CONFIG_DESC_LEN 9
#define TUD_CDC_DESC_LEN 66
#define TUD_MSC_DESC_LEN 23
#define TUD_CONFIG_DESCRIPTOR(...) 0
#define TUD_CDC_DESCRIPTOR(...) 0
#define TUD_MSC_DESCRIPTOR(...) 0
typedef struct {
    unsigned bLength,bDescriptorType,bcdUSB,bDeviceClass,bDeviceSubClass,bDeviceProtocol;
    unsigned bMaxPacketSize0,idVendor,idProduct,bcdDevice,iManufacturer,iProduct,iSerialNumber,bNumConfigurations;
} tusb_desc_device_t;
typedef void *tinyusb_msc_storage_handle_t;
enum {TINYUSB_MSC_STORAGE_MOUNT_USB,TINYUSB_MSC_STORAGE_MOUNT_APP,TINYUSB_CDC_ACM_0};
typedef struct { struct { bool auto_mount_off; } user_flags; } tinyusb_msc_driver_config_t;
typedef struct {
    struct { sdmmc_card_t *card; } medium;
    int mount_point;
    struct { const char *base_path; struct { bool format_if_mount_failed; int max_files; } config; bool do_not_format; } fat_fs;
} tinyusb_msc_storage_config_t;
typedef struct { struct { const tusb_desc_device_t *device; const uint8_t *full_speed_config; const char **string; int string_count; } descriptor; } tinyusb_config_t;
#define TINYUSB_DEFAULT_CONFIG() ((tinyusb_config_t){0})
typedef struct { int cdc_port; } tinyusb_config_cdcacm_t;
esp_err_t esp_vfs_fat_sdcard_unmount(const char *,sdmmc_card_t *);
esp_err_t sdmmc_host_init_slot(int,const sdmmc_slot_config_t *);
esp_err_t sdmmc_card_init(const sdmmc_host_t *,sdmmc_card_t *);
esp_err_t sdmmc_host_deinit(void);
esp_err_t esp_efuse_mac_get_default(uint8_t *);
esp_err_t tinyusb_msc_install_driver(const tinyusb_msc_driver_config_t *);
esp_err_t tinyusb_msc_new_storage_sdmmc(const tinyusb_msc_storage_config_t *,tinyusb_msc_storage_handle_t *);
esp_err_t tinyusb_driver_install(const tinyusb_config_t *);
esp_err_t tinyusb_cdcacm_init(const tinyusb_config_cdcacm_t *);
esp_err_t tinyusb_console_init(int);
esp_err_t tinyusb_msc_delete_storage(tinyusb_msc_storage_handle_t);
esp_err_t tinyusb_msc_uninstall_driver(void);
int64_t esp_timer_get_time(void);
esp_err_t aw9523_read_port_checked(uint8_t,uint8_t *);
bool tud_mounted(void);
void tud_connect(void);
void tud_disconnect(void);
'''
harness = r'''
#include "usb_sd.c"
static int fail_at, unmounts, deinitializations, deletes, uninstalls, connects, disconnects;
static bool local_owned, raw_ready, exported, pc, i2c_ok;
static uint8_t port_value;
static int64_t now;
static int result(int step) { return fail_at==step?ESP_FAIL:ESP_OK; }
esp_err_t esp_vfs_fat_sdcard_unmount(const char *path,sdmmc_card_t *card)
{assert(!strcmp(path,"/sdcard")&&card&&local_owned);local_owned=false;++unmounts;return result(1);}
esp_err_t host_init(void) { assert(!local_owned);return result(2); }
esp_err_t sdmmc_host_init_slot(int slot,const sdmmc_slot_config_t *c)
{(void)slot;assert(c->width==4&&c->clk==3&&c->cmd==4&&c->d0==2&&c->d1==1&&c->d2==6&&c->d3==5);return result(3);}
esp_err_t sdmmc_card_init(const sdmmc_host_t *h,sdmmc_card_t *c)
{assert(h->flags==4&&c);raw_ready=fail_at!=4;return result(4);}
esp_err_t sdmmc_host_deinit(void) {assert(!exported);raw_ready=false;++deinitializations;return ESP_OK;}
esp_err_t esp_efuse_mac_get_default(uint8_t *mac) {memcpy(mac,"ABCDEF",6);return result(5);}
esp_err_t tinyusb_msc_install_driver(const tinyusb_msc_driver_config_t *c)
{assert(!local_owned&&raw_ready&&c->user_flags.auto_mount_off);return result(6);}
esp_err_t tinyusb_msc_new_storage_sdmmc(const tinyusb_msc_storage_config_t *c,tinyusb_msc_storage_handle_t *h)
{assert(c->medium.card==s_card&&!local_owned&&c->mount_point==TINYUSB_MSC_STORAGE_MOUNT_USB);
 assert(c->fat_fs.do_not_format&&!c->fat_fs.config.format_if_mount_failed);*h=(void *)1;return result(7);}
esp_err_t tinyusb_driver_install(const tinyusb_config_t *c)
{assert(!local_owned&&raw_ready&&s_storage&&c->descriptor.device&&c->descriptor.full_speed_config);
 assert(c->descriptor.string_count==6&&!strcmp(s_serial,"414243444546"));exported=fail_at!=8;return result(8);}
esp_err_t tinyusb_cdcacm_init(const tinyusb_config_cdcacm_t *c) {assert(exported&&c);return result(9);}
esp_err_t tinyusb_console_init(int c) {(void)c;assert(exported);return result(10);}
esp_err_t tinyusb_msc_delete_storage(tinyusb_msc_storage_handle_t h) {assert(h&&!exported);++deletes;return ESP_OK;}
esp_err_t tinyusb_msc_uninstall_driver(void) {assert(!exported);++uninstalls;return ESP_OK;}
int64_t esp_timer_get_time(void) {return now;}
esp_err_t aw9523_read_port_checked(uint8_t p,uint8_t *value) {assert(p==1);*value=port_value;return i2c_ok?ESP_OK:ESP_FAIL;}
bool tud_mounted(void) {return pc;}
void tud_connect(void) {++connects;}
void tud_disconnect(void) {++disconnects;}
static void reset(int failure) {
    free(s_card);s_card=NULL;s_storage=NULL;s_ready=false;s_vbus=s_candidate=s_host=-1;
    s_candidate_since=s_last_log=now=0;fail_at=failure;
    unmounts=deinitializations=deletes=uninstalls=connects=disconnects=0;
    local_owned=i2c_ok=true;raw_ready=exported=pc=false;port_value=0;
}
int main(void) {
    sdmmc_card_t local;
    reset(0);assert(usb_sd_start(NULL)==ESP_ERR_INVALID_ARG&&unmounts==0);
    assert(usb_sd_start(&local)==ESP_OK&&!local_owned&&exported&&s_ready&&s_card);
    assert(usb_sd_start(&local)==ESP_ERR_INVALID_ARG&&unmounts==1);
    for(int failure=1;failure<=8;++failure) {
        reset(failure);assert(usb_sd_start(&local)!=ESP_OK&&!local_owned&&!s_ready&&!s_card&&!exported);
        if(failure==8) assert(deletes==1&&uninstalls==1);
        if(failure==7) assert(!deletes&&uninstalls==1);
    }
    for(int failure=9;failure<=10;++failure) {
        reset(failure);assert(usb_sd_start(&local)==ESP_OK&&s_ready&&s_card&&exported&&!local_owned&&!deletes);
    }
    reset(0);assert(usb_sd_start(&local)==ESP_OK);
    usb_sd_process();assert(s_vbus==-1&&!connects);
    now=149999;usb_sd_process();assert(s_vbus==-1);
    now=150000;usb_sd_process();assert(s_vbus==1&&connects==1);
    pc=true;usb_sd_process();assert(s_host==1);
    port_value=1;now=200000;usb_sd_process();assert(!disconnects);
    now=350000;usb_sd_process();assert(s_vbus==0&&s_host==0&&disconnects==1&&exported&&!local_owned);
    port_value=0;now=400000;usb_sd_process();now=550000;usb_sd_process();assert(s_vbus==1&&connects==2);
    i2c_ok=false;usb_sd_process();assert(s_vbus==-1&&disconnects==1&&exported);
    free(s_card);s_card=NULL;
    puts("PASS: local FAT ownership released before export; startup cleanup; CDC failure preserves live disk; VBUS debounce/replug/unknown status");
}
'''

with tempfile.TemporaryDirectory(prefix="deepstoa-sd-usb-") as tmp:
    tmp = Path(tmp)
    (tmp / "mock.h").write_text(mock, encoding="utf-8")
    for header in ["sdkconfig.h", "aw9523.h", "deepstoa_v1.h", "esp_log.h", "esp_mac.h",
                   "esp_timer.h", "esp_vfs_fat.h", "driver/sdmmc_host.h", "tinyusb.h",
                   "tinyusb_default_config.h", "tinyusb_msc.h", "tinyusb_cdc_acm.h",
                   "tinyusb_console.h", "esp_err.h", "sdmmc_cmd.h"]:
        path = tmp / header
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#include "mock.h"\n', encoding="ascii")
    for name in ["usb_sd.c", "usb_sd.h"]:
        (tmp / name).write_bytes((root / "main" / name).read_bytes())
    (tmp / "test.c").write_text(harness, encoding="utf-8")
    compiler = shutil.which("gcc") or "C:/mingw64/bin/gcc.exe"
    executable = tmp / "test.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                    "-I", str(tmp), str(tmp / "test.c"), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True, timeout=5)
