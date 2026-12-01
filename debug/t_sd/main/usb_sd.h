#pragma once
#include "esp_err.h"
#include "sdmmc_cmd.h"

/* Consumes the local mount, including on failure. Never use card afterwards.
 * Does not format the card or access FAT while the host owns the medium. */
esp_err_t usb_sd_start(sdmmc_card_t *card);
void usb_sd_process(void);
