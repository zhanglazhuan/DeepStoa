#include "usb_sd.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include "sdkconfig.h"
#include "aw9523.h"
#include "deepstoa_v1.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "driver/sdmmc_host.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"

static const char *TAG = "t_sd_usb";
static sdmmc_card_t *s_card;
static tinyusb_msc_storage_handle_t s_storage;
static bool s_ready;
static int s_vbus = -1, s_candidate = -1, s_host = -1;
static int64_t s_candidate_since, s_last_log;

enum { ITF_CDC, ITF_CDC_DATA, ITF_MSC, ITF_COUNT };
#define CONFIG_LENGTH (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN)
static const tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A, .idProduct = 0x4002,
    .bcdDevice = 0x0100,
    .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3,
    .bNumConfigurations = 1,
};
static const uint8_t s_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_LENGTH, 0, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_MSC_DESCRIPTOR(ITF_MSC, 5, 0x03, 0x83, 64),
};
static char s_serial[13];
static const char *s_strings[] = {
    (const char[]){0x09, 0x04}, "DeepStoa", "DeepStoa SD + Serial",
    s_serial, "Diagnostic console", "SD card",
};

static esp_err_t init_raw_card(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_4BIT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = DEEPV1_PIN_SD_CLK;
    slot.cmd = DEEPV1_PIN_SD_CMD;
    slot.d0 = DEEPV1_PIN_SD_DAT0;
    slot.d1 = DEEPV1_PIN_SD_DAT1;
    slot.d2 = DEEPV1_PIN_SD_DAT2;
    slot.d3 = DEEPV1_PIN_SD_DAT3;
    slot.width = 4;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    s_card = calloc(1, sizeof(*s_card));
    if (!s_card) return ESP_ERR_NO_MEM;
    esp_err_t err = host.init();
    if (err != ESP_OK) goto free_card;
    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err == ESP_OK) err = sdmmc_card_init(&host, s_card);
    if (err == ESP_OK) return ESP_OK;
    sdmmc_host_deinit();
free_card:
    free(s_card);
    s_card = NULL;
    return err;
}

esp_err_t usb_sd_start(sdmmc_card_t *card)
{
    if (!card || s_ready) return ESP_ERR_INVALID_ARG;
    ESP_LOGI(TAG, "Closing local FAT mount before USB export; console will re-enumerate");
    /* All t_sd file handles are closed before this call. IDF frees card here. */
    esp_err_t err = esp_vfs_fat_sdcard_unmount("/sdcard", card);
    if (err != ESP_OK) return err;
    err = init_raw_card();
    if (err != ESP_OK) return err;
    uint8_t mac[6];
    err = esp_efuse_mac_get_default(mac);
    if (err != ESP_OK) goto free_card;
    snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    tinyusb_msc_driver_config_t msc = {0};
    /* Eject/disconnect must never silently mount FAT on the application side. */
    msc.user_flags.auto_mount_off = 1;
    err = tinyusb_msc_install_driver(&msc);
    if (err != ESP_OK) goto free_card;
    tinyusb_msc_storage_config_t storage = {
        .medium.card = s_card,
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .fat_fs = {
            .base_path = NULL,
            .config = {.format_if_mount_failed = false, .max_files = 5},
            .do_not_format = true,
        },
    };
    err = tinyusb_msc_new_storage_sdmmc(&storage, &s_storage);
    if (err != ESP_OK) goto uninstall_msc;
    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG();
    config.descriptor.device = &s_device;
    config.descriptor.full_speed_config = s_configuration;
    config.descriptor.string = s_strings;
    config.descriptor.string_count = sizeof(s_strings) / sizeof(s_strings[0]);
    err = tinyusb_driver_install(&config);
    if (err != ESP_OK) goto delete_storage;
    tinyusb_config_cdcacm_t cdc = {.cdc_port = TINYUSB_CDC_ACM_0};
    err = tinyusb_cdcacm_init(&cdc);
    if (err == ESP_OK) err = tinyusb_console_init(TINYUSB_CDC_ACM_0);
    if (err != ESP_OK) {
        /* Disk may already be visible. Keep its live backing card; no unsafe
         * teardown while the USB task could be servicing a host write. */
        ESP_LOGW(TAG, "CDC console unavailable: %s; keeping the USB disk active", esp_err_to_name(err));
    }
    s_ready = true;
    ESP_LOGI(TAG, "USB MSC READY: SD read/write via PC; local FAT access disabled until reboot");
    return ESP_OK;
delete_storage:
    tinyusb_msc_delete_storage(s_storage);
    s_storage = NULL;
uninstall_msc:
    tinyusb_msc_uninstall_driver();
free_card:
    sdmmc_host_deinit();
    free(s_card);
    s_card = NULL;
    return err;
}

void usb_sd_process(void)
{
    if (!s_ready) return;
    int64_t now = esp_timer_get_time();
    uint8_t port;
    bool status_changed = false;
    esp_err_t err = aw9523_read_port_checked(AW9523_GET_PORT(DEEPV1_AW_PIN_USB_DETECT), &port);
    if (err == ESP_OK) {
        int value = !(port & (1U << AW9523_GET_BIT(DEEPV1_AW_PIN_USB_DETECT)));
        if (value != s_candidate) {
            s_candidate = value;
            s_candidate_since = now;
        }
        if (now - s_candidate_since >= 150000 && value != s_vbus) {
            s_vbus = value;
            if (value) tud_connect();
            else tud_disconnect();
            status_changed = true;
        }
    } else if (s_vbus != -1 || s_candidate != -1) {
        /* An I2C failure is unknown USB power, never evidence of unplugging. */
        s_vbus = s_candidate = -1;
        status_changed = true;
    }
    int host = s_vbus == 0 ? 0 : tud_mounted();
    if (host != s_host) { s_host = host; status_changed = true; }
    if (status_changed || now - s_last_log >= 5000000) {
        s_last_log = now;
        ESP_LOGI(TAG, "USB power=%s PC enumerated=%s owner=USB (no local FAT access)",
                 s_vbus < 0 ? "unknown" : s_vbus ? "present" : "absent", host ? "YES" : "NO");
    }
}
