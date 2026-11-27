#include "wifi_service.h"
#include "wifi_manager.h"
#include "wifi_store.h"
#include "app_storage.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdlib.h>

static const char *TAG = "wifi_svc";
static SemaphoreHandle_t operations;
static EventGroupHandle_t ready;
static QueueHandle_t requests;
#define BOOT_DONE BIT0
#define RADIO_KEY "cfg_wifi"  /* Existing Settings blob: int, 0 or 1. */

void wifi_service_begin(void)
{
    xEventGroupWaitBits(ready, BOOT_DONE, pdFALSE, pdTRUE, portMAX_DELAY);
    xSemaphoreTakeRecursive(operations, portMAX_DELAY);
}

void wifi_service_end(void) { xSemaphoreGiveRecursive(operations); }

bool wifi_service_busy(void)
{
    return ready && (!(xEventGroupGetBits(ready) & BOOT_DONE) ||
                     xSemaphoreGetMutexHolder(operations) != NULL);
}

static void connect_known(void)
{
    if (wifi_is_connected() || !wifi_store_count()) return;
    const unsigned capacity = 32;
    wifi_ap_record_t *aps = calloc(capacity, sizeof(*aps));
    if (!aps) { ESP_LOGW(TAG, "No memory for automatic network scan"); return; }
    uint16_t found = 0;
    esp_err_t err = wifi_scan(aps, capacity, &found, 0);
    wifi_cred_t best = {0};
    int rssi = -129;
    if (err == ESP_OK) {
        for (unsigned i = 0; i < found; ++i) {
            const wifi_cred_t *saved = wifi_store_find((const char *)aps[i].ssid);
            if (saved && saved->auto_connect && aps[i].rssi > rssi) {
                best = *saved;
                rssi = aps[i].rssi;
            }
        }
    }
    free(aps);
    if (err != ESP_OK) { ESP_LOGW(TAG, "Startup scan failed: %s", esp_err_to_name(err)); return; }
    if (!best.ssid[0]) { ESP_LOGI(TAG, "No visible saved network allows automatic connection"); return; }
    ESP_LOGI(TAG, "Auto-connect to saved network (%d dBm)", rssi);
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        if (attempt) {
            ESP_LOGI(TAG, "Retrying saved network (%u/3)", attempt + 1);
            vTaskDelay(pdMS_TO_TICKS(2000 * attempt));
        }
        err = wifi_connect(best.ssid, best.password);
        if (err == ESP_OK) break;
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Auto-connect failed: %s; radio remains enabled", esp_err_to_name(err));
}

static esp_err_t apply_enabled(bool enabled, bool persist)
{
    esp_err_t err = enabled ? wifi_start() : wifi_stop();
    if (err != ESP_OK) return err;
    bool saved = true;
    if (persist) {
        struct fdb_blob blob;
        int value = enabled ? 1 : 0;
        saved = app_storage_set_blob("settings", RADIO_KEY,
            fdb_blob_make(&blob, &value, sizeof(value))) == FDB_NO_ERR;
        if (!saved) ESP_LOGE(TAG, "Radio changed, but saving Wi-Fi preference failed");
    }
    if (enabled) connect_known();
    return saved ? ESP_OK : ESP_FAIL;
}

esp_err_t wifi_service_set_enabled(bool enabled)
{
    wifi_service_begin();
    esp_err_t err = apply_enabled(enabled, true);
    wifi_service_end();
    return err;
}

esp_err_t wifi_service_request_enabled(bool enabled)
{
    return requests && xQueueSend(requests, &enabled, 0) == pdTRUE ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static void service_task(void *arg)
{
    bool enabled = (bool)(intptr_t)arg;
    xSemaphoreTakeRecursive(operations, portMAX_DELAY);
    if (enabled) {
        ESP_LOGI(TAG, "Restoring enabled Wi-Fi at boot (%u saved networks)", wifi_store_count());
        esp_err_t err = apply_enabled(true, false);
        if (err != ESP_OK) ESP_LOGW(TAG, "Wi-Fi restore failed: %s", esp_err_to_name(err));
    } else ESP_LOGI(TAG, "Wi-Fi remains OFF (saved preference or unconfigured)");
    xSemaphoreGiveRecursive(operations);
    xEventGroupSetBits(ready, BOOT_DONE);
    for (;;) {
        if (xQueueReceive(requests, &enabled, portMAX_DELAY) == pdTRUE) {
            esp_err_t err = wifi_service_set_enabled(enabled);
            if (err != ESP_OK) ESP_LOGW(TAG, "Radio request failed: %s", esp_err_to_name(err));
        }
    }
}

esp_err_t wifi_service_init(void)
{
    if (ready) return ESP_OK;
    operations = xSemaphoreCreateRecursiveMutex();
    ready = xEventGroupCreate();
    requests = xQueueCreate(4, sizeof(bool));
    if (!operations || !ready || !requests) goto fail;
    struct fdb_blob blob;
    int enabled = 0;
    if (app_storage_get_blob("settings", RADIO_KEY, fdb_blob_make(&blob, &enabled, sizeof(enabled))) != sizeof(enabled))
        enabled = 0;
    if (xTaskCreate(service_task, "wifi_service", 4096, (void *)(intptr_t)(enabled == 1), 4, NULL) == pdPASS)
        return ESP_OK;
fail:
    if (requests) vQueueDelete(requests);
    if (ready) vEventGroupDelete(ready);
    if (operations) vSemaphoreDelete(operations);
    requests = NULL; ready = NULL; operations = NULL;
    return ESP_ERR_NO_MEM;
}
