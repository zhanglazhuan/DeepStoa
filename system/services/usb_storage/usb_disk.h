#pragma once
#include <stdbool.h>
#include "esp_err.h"
/* Caller must already have unmounted FAT and blocked all application SD I/O. */
esp_err_t usb_disk_start(void);
/* Keeps CDC/USB alive until queued MSC writes drain. Reboot after ESP_OK. */
esp_err_t usb_disk_prepare_restart(void);
bool usb_disk_enumerated(void);
