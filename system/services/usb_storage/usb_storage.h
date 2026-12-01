#pragma once
#include <stdbool.h>
#include "esp_err.h"
typedef enum { USB_STORAGE_LOCAL, USB_STORAGE_ENTERING, USB_STORAGE_ACTIVE,
               USB_STORAGE_STOPPING, USB_STORAGE_ERROR } usb_storage_state_t;
/* UI thread only. Off at every boot; cable presence never starts export. */
esp_err_t usb_storage_init(void);
void usb_storage_process(void);
bool usb_storage_connected(void);
bool usb_storage_enumerated(void);
usb_storage_state_t usb_storage_state(void);
const char *usb_storage_error(void);
esp_err_t usb_storage_enable(void);
void usb_storage_disable(void);
/* Terminal operation for system shutdown. Retry until deferred writes drain;
 * do not resume normal USB processing after success. */
esp_err_t usb_storage_prepare_shutdown(void);
