#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Call once after SD storage, the time service and wifi_manager_init(). */
esp_err_t wifi_service_init(void);
/* Serialize blocking Wi-Fi operations; never call these on the LVGL thread. */
void wifi_service_begin(void);
void wifi_service_end(void);
bool wifi_service_busy(void);
esp_err_t wifi_service_set_enabled(bool enabled);
/* Nonblocking radio switch for system UI, independent of Settings. */
esp_err_t wifi_service_request_enabled(bool enabled);
