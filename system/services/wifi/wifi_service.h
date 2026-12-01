#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "wifi_manager.h"

#define WIFI_SERVICE_SCAN_MAX 16
typedef enum {
    WIFI_OP_ENABLE, WIFI_OP_DISABLE, WIFI_OP_SCAN, WIFI_OP_CONNECT,
    WIFI_OP_DISCONNECT, WIFI_OP_FORGET
} wifi_operation_t;
typedef struct {
    wifi_operation_t operation;
    uint32_t token;
    esp_err_t error;
    uint16_t found;
    wifi_ap_record_t records[WIFI_SERVICE_SCAN_MAX];
} wifi_service_result_t;

/* Bounded system queue; results contain no pointers into an App. */
esp_err_t wifi_service_submit(wifi_operation_t operation, uint32_t token,
                              const char *ssid, const char *password);
bool wifi_service_try_take_result(wifi_service_result_t *result);

/* Call once after SD storage, the time service and wifi_manager_init(). */
esp_err_t wifi_service_init(void);
/* Serialize blocking Wi-Fi operations; never call these on the LVGL thread. */
void wifi_service_begin(void);
void wifi_service_end(void);
bool wifi_service_busy(void);
esp_err_t wifi_service_set_enabled(bool enabled);
/* Nonblocking radio switch for system UI, independent of Settings. */
esp_err_t wifi_service_request_enabled(bool enabled);
