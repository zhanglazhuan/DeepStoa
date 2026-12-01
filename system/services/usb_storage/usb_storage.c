#include "usb_storage.h"
#include "usb_disk.h"
#include "sd_access_guard.h"
#include "fs_control.h"
#include "audio_service.h"
#include "log_system.h"
#include "ota.h"
#include "aw9523.h"
#include "deepstoa_v1.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_ota_ops.h"
#include "esp_log.h"
#include <stdio.h>

static const char *TAG = "usb_storage";
typedef struct {
    usb_storage_state_t state;
    int usb, candidate;
    int64_t changed, next_poll, entered;
    char error[128];
    bool initialized;
} usb_storage_ctx_t;

static usb_storage_ctx_t s_usb_storage_ctx = {
    .usb = -1,
    .candidate = -1,
};

esp_err_t usb_storage_init(void)
{
    esp_err_t err = sd_access_guard_init();
    s_usb_storage_ctx.initialized = err == ESP_OK;
    return err;
}

bool usb_storage_connected(void) { return s_usb_storage_ctx.usb == 1; }
bool usb_storage_enumerated(void) { return s_usb_storage_ctx.state == USB_STORAGE_ACTIVE && usb_disk_enumerated(); }
usb_storage_state_t usb_storage_state(void) { return s_usb_storage_ctx.state; }
const char *usb_storage_error(void) { return s_usb_storage_ctx.error; }

static void cancel_entry(const char *error)
{
    /* This function is only used before a live USB disk exists. */
    if (!fs_control_is_mounted()) {
        esp_err_t err = fs_control_init();
        if (err != ESP_OK) {
            snprintf(s_usb_storage_ctx.error, sizeof(s_usb_storage_ctx.error), "SD recovery failed. Restart the device.");
            s_usb_storage_ctx.state = USB_STORAGE_ERROR;
            return; /* Preserve the block if the SD filesystem is unavailable. */
        }
    }
    sd_access_guard_block(false);
    snprintf(s_usb_storage_ctx.error, sizeof(s_usb_storage_ctx.error), "%s", error);
    s_usb_storage_ctx.state = USB_STORAGE_ERROR;
}

esp_err_t usb_storage_enable(void)
{
    if (!s_usb_storage_ctx.initialized || (s_usb_storage_ctx.state != USB_STORAGE_LOCAL && s_usb_storage_ctx.state != USB_STORAGE_ERROR) ||
        !usb_storage_connected() || !fs_control_is_mounted()) return ESP_ERR_INVALID_STATE;
    ota_state_t ota = ota_get_state();
    if (ota == OTA_CHECKING || ota == OTA_DOWNLOADING || ota == OTA_VERIFYING || ota == OTA_READY) {
        snprintf(s_usb_storage_ctx.error, sizeof(s_usb_storage_ctx.error), "Finish the firmware update before enabling USB drive.");
        return ESP_ERR_INVALID_STATE;
    }
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t image_state;
    if (running && esp_ota_get_state_partition(running, &image_state) == ESP_OK &&
        image_state == ESP_OTA_IMG_PENDING_VERIFY) {
        snprintf(s_usb_storage_ctx.error, sizeof(s_usb_storage_ctx.error), "Wait for startup verification before enabling USB drive.");
        return ESP_ERR_INVALID_STATE;
    }
    s_usb_storage_ctx.error[0] = 0;
    /* Stop and save playback before blocking SD writes. */
    audio_service_stop();
    log_system_shutdown();
    sd_access_guard_block(true);
    s_usb_storage_ctx.entered = esp_timer_get_time();
    s_usb_storage_ctx.state = USB_STORAGE_ENTERING;
    return ESP_OK;
}

void usb_storage_disable(void)
{
    if (s_usb_storage_ctx.state == USB_STORAGE_ACTIVE) s_usb_storage_ctx.state = USB_STORAGE_STOPPING;
}

esp_err_t usb_storage_prepare_shutdown(void)
{
    if (s_usb_storage_ctx.state != USB_STORAGE_ACTIVE && s_usb_storage_ctx.state != USB_STORAGE_STOPPING) return ESP_OK;
    esp_err_t err = usb_disk_prepare_restart();
    if (err == ESP_OK) s_usb_storage_ctx.state = USB_STORAGE_LOCAL;
    return err;
}

void usb_storage_process(void)
{
    if (!s_usb_storage_ctx.initialized) return;
    int64_t now = esp_timer_get_time();
    if (now < s_usb_storage_ctx.next_poll) return;
    s_usb_storage_ctx.next_poll = now + 100000;
    uint8_t port;
    if (aw9523_read_port_checked(AW9523_GET_PORT(DEEPV1_AW_PIN_USB_DETECT), &port) == ESP_OK) {
        int value = !(port & (1U << AW9523_GET_BIT(DEEPV1_AW_PIN_USB_DETECT)));
        if (value != s_usb_storage_ctx.candidate) { s_usb_storage_ctx.candidate = value; s_usb_storage_ctx.changed = now; }
        if (now - s_usb_storage_ctx.changed >= 150000) s_usb_storage_ctx.usb = value;
    } else {
        /* Unknown is not an unplug event. Do not reboot on an I2C fault. */
        s_usb_storage_ctx.usb = s_usb_storage_ctx.candidate = -1;
    }
    if (s_usb_storage_ctx.state == USB_STORAGE_ENTERING) {
        if (s_usb_storage_ctx.usb == 0) { cancel_entry("USB disconnected before export."); return; }
        if (now - s_usb_storage_ctx.entered > 5000000) { cancel_entry("SD card is busy. Close active operations and try again."); return; }
        /* Allow the next LVGL frame to display the switching message first. */
        if (now - s_usb_storage_ctx.entered < 250000 || !sd_access_guard_idle() || s_usb_storage_ctx.usb != 1) return;
        esp_err_t err = fs_control_unmount();
        if (err == ESP_OK) err = usb_disk_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "USB export failed: %s", esp_err_to_name(err));
            cancel_entry("Cannot start USB drive. SD access restored if available.");
        } else s_usb_storage_ctx.state = USB_STORAGE_ACTIVE;
    } else if (s_usb_storage_ctx.state == USB_STORAGE_ACTIVE && s_usb_storage_ctx.usb == 0) {
        ESP_LOGI(TAG, "USB unplugged: ending drive mode and restarting after pending writes");
        s_usb_storage_ctx.state = USB_STORAGE_STOPPING;
    }
    if (s_usb_storage_ctx.state == USB_STORAGE_STOPPING) {
        esp_err_t err = usb_disk_prepare_restart();
        if (err == ESP_OK) esp_restart();
        else if (err != ESP_ERR_INVALID_STATE)
            snprintf(s_usb_storage_ctx.error, sizeof(s_usb_storage_ctx.error), "Waiting for USB writes to finish: %s", esp_err_to_name(err));
    }
}
