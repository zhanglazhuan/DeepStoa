#include "usb_disk.h"
#include "sdmmc_cmd.h"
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
typedef struct {
    sdmmc_card_t *card;
    tinyusb_msc_storage_handle_t storage;
    bool ready;
    char serial[13];
    const char *strings[6];
} usb_disk_ctx_t;

static usb_disk_ctx_t s_usb_disk_ctx = {
    .strings = {
        (const char[]){0x09, 0x04}, "DeepStoa", "DeepStoa SD + Serial",
        s_usb_disk_ctx.serial, "Diagnostic console", "SD card",
    },
};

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
    s_usb_disk_ctx.card = calloc(1, sizeof(*s_usb_disk_ctx.card));
    if (!s_usb_disk_ctx.card) return ESP_ERR_NO_MEM;
    esp_err_t err = host.init();
    if (err != ESP_OK) goto free_card;
    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err == ESP_OK) err = sdmmc_card_init(&host, s_usb_disk_ctx.card);
    if (err == ESP_OK) return ESP_OK;
    sdmmc_host_deinit();
free_card:
    free(s_usb_disk_ctx.card);
    s_usb_disk_ctx.card = NULL;
    return err;
}

esp_err_t usb_disk_start(void)
{
    if (s_usb_disk_ctx.ready) return ESP_ERR_INVALID_STATE;
    esp_err_t err = init_raw_card();
    if (err != ESP_OK) return err;
    uint8_t mac[6];
    err = esp_efuse_mac_get_default(mac);
    if (err != ESP_OK) goto free_card;
    snprintf(s_usb_disk_ctx.serial, sizeof(s_usb_disk_ctx.serial), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    tinyusb_msc_driver_config_t msc = {0};
    /* Eject/disconnect must never silently mount FAT on the application side. */
    msc.user_flags.auto_mount_off = 1;
    err = tinyusb_msc_install_driver(&msc);
    if (err != ESP_OK) goto free_card;
    tinyusb_msc_storage_config_t storage = {
        .medium.card = s_usb_disk_ctx.card,
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .fat_fs = {
            .base_path = NULL,
            .config = {.format_if_mount_failed = false, .max_files = 5},
            .do_not_format = true,
        },
    };
    err = tinyusb_msc_new_storage_sdmmc(&storage, &s_usb_disk_ctx.storage);
    if (err != ESP_OK) goto uninstall_msc;
    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG();
    config.descriptor.device = &s_device;
    config.descriptor.full_speed_config = s_configuration;
    config.descriptor.string = s_usb_disk_ctx.strings;
    config.descriptor.string_count = sizeof(s_usb_disk_ctx.strings) / sizeof(s_usb_disk_ctx.strings[0]);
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
    s_usb_disk_ctx.ready = true;
    ESP_LOGI(TAG, "USB MSC READY: SD read/write via PC; local FAT access disabled until reboot");
    return ESP_OK;
delete_storage:
    tinyusb_msc_delete_storage(s_usb_disk_ctx.storage);
    s_usb_disk_ctx.storage = NULL;
uninstall_msc:
    tinyusb_msc_uninstall_driver();
free_card:
    sdmmc_host_deinit();
    free(s_usb_disk_ctx.card);
    s_usb_disk_ctx.card = NULL;
    return err;
}

/* This is a terminal release: the caller reboots afterwards. The CDC/USB task
 * stays alive while MSC's deferred writes drain. Never free its backing card
 * until the storage object confirms that no writes are pending. */
esp_err_t usb_disk_prepare_restart(void)
{
    if (!s_usb_disk_ctx.ready) return ESP_ERR_INVALID_STATE;
    tud_disconnect();
    if (s_usb_disk_ctx.storage) {
        esp_err_t err = tinyusb_msc_delete_storage(s_usb_disk_ctx.storage);
        if (err != ESP_OK) return err;
        s_usb_disk_ctx.storage = NULL;
    }
    tinyusb_msc_uninstall_driver();
    sdmmc_host_deinit();
    free(s_usb_disk_ctx.card);
    s_usb_disk_ctx.card = NULL;
    s_usb_disk_ctx.ready = false;
    return ESP_OK;
}
bool usb_disk_enumerated(void) { return s_usb_disk_ctx.ready && tud_mounted(); }
