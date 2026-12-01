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
#include <string.h>
#include <stdio.h>

static const char *TAG = "wifi_svc";
typedef struct {
    wifi_operation_t operation;
    uint32_t token;
    char ssid[33], password[65];
} wifi_request_t;

typedef struct {
    SemaphoreHandle_t operations;
    EventGroupHandle_t ready;
    QueueHandle_t requests, results;
} wifi_service_ctx_t;

static wifi_service_ctx_t s_wifi_service_ctx;
#define BOOT_DONE BIT0
#define RADIO_KEY "cfg_wifi"  /* Existing Settings blob: int, 0 or 1. */

void wifi_service_begin(void)
{
    xEventGroupWaitBits(s_wifi_service_ctx.ready, BOOT_DONE, pdFALSE, pdTRUE, portMAX_DELAY);
    xSemaphoreTakeRecursive(s_wifi_service_ctx.operations, portMAX_DELAY);
}

void wifi_service_end(void) { xSemaphoreGiveRecursive(s_wifi_service_ctx.operations); }

bool wifi_service_busy(void)
{
    return s_wifi_service_ctx.ready && (!(xEventGroupGetBits(s_wifi_service_ctx.ready) & BOOT_DONE) ||
                     xSemaphoreGetMutexHolder(s_wifi_service_ctx.operations) != NULL);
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

esp_err_t wifi_service_submit(wifi_operation_t operation, uint32_t token,
                              const char *ssid, const char *password)
{
    if (operation < WIFI_OP_ENABLE || operation > WIFI_OP_FORGET) return ESP_ERR_INVALID_ARG;
    wifi_request_t request = {.operation = operation, .token = token};
    if (ssid) snprintf(request.ssid, sizeof(request.ssid), "%s", ssid);
    if (password) snprintf(request.password, sizeof(request.password), "%s", password);
    return s_wifi_service_ctx.requests && xQueueSend(s_wifi_service_ctx.requests, &request, 0) == pdTRUE
        ? ESP_OK : ESP_ERR_INVALID_STATE;
}

bool wifi_service_try_take_result(wifi_service_result_t *result)
{
    return result && s_wifi_service_ctx.results &&
        xQueueReceive(s_wifi_service_ctx.results, result, 0) == pdTRUE;
}

esp_err_t wifi_service_request_enabled(bool enabled)
{
    return wifi_service_submit(enabled ? WIFI_OP_ENABLE : WIFI_OP_DISABLE, 0, NULL, NULL);
}

static void service_task(void *arg)
{
    bool enabled = (bool)(intptr_t)arg;
    xSemaphoreTakeRecursive(s_wifi_service_ctx.operations, portMAX_DELAY);
    if (enabled) {
        ESP_LOGI(TAG, "Restoring enabled Wi-Fi at boot (%u saved networks)", wifi_store_count());
        esp_err_t err = apply_enabled(true, false);
        if (err != ESP_OK) ESP_LOGW(TAG, "Wi-Fi restore failed: %s", esp_err_to_name(err));
    } else ESP_LOGI(TAG, "Wi-Fi remains OFF (saved preference or unconfigured)");
    xSemaphoreGiveRecursive(s_wifi_service_ctx.operations);
    xEventGroupSetBits(s_wifi_service_ctx.ready, BOOT_DONE);
    wifi_request_t request;
    for (;;) {
        if (xQueueReceive(s_wifi_service_ctx.requests, &request, portMAX_DELAY) != pdTRUE) continue;
        wifi_service_result_t result = {.operation = request.operation, .token = request.token};
        wifi_service_begin();
        switch (request.operation) {
        case WIFI_OP_ENABLE: result.error = apply_enabled(true, true); break;
        case WIFI_OP_DISABLE: result.error = apply_enabled(false, true); break;
        case WIFI_OP_SCAN:
            result.error = wifi_scan(result.records, WIFI_SERVICE_SCAN_MAX, &result.found, 0); break;
        case WIFI_OP_CONNECT: result.error = wifi_connect(request.ssid, request.password); break;
        case WIFI_OP_DISCONNECT: result.error = wifi_disconnect(); break;
        case WIFI_OP_FORGET: result.error = wifi_forget(request.ssid); break;
        }
        wifi_service_end();
        /* One UI client; a reopened App discards the previous session's token. */
        if (request.token) xQueueOverwrite(s_wifi_service_ctx.results, &result);
        if (result.error != ESP_OK) ESP_LOGW(TAG, "Wi-Fi operation failed: %s", esp_err_to_name(result.error));
    }
}

esp_err_t wifi_service_init(void)
{
    if (s_wifi_service_ctx.ready) return ESP_OK;
    s_wifi_service_ctx.operations = xSemaphoreCreateRecursiveMutex();
    s_wifi_service_ctx.ready = xEventGroupCreate();
    s_wifi_service_ctx.requests = xQueueCreate(4, sizeof(wifi_request_t));
    s_wifi_service_ctx.results = xQueueCreate(1, sizeof(wifi_service_result_t));
    if (!s_wifi_service_ctx.operations || !s_wifi_service_ctx.ready || !s_wifi_service_ctx.requests || !s_wifi_service_ctx.results) goto fail;
    struct fdb_blob blob;
    int enabled = 0;
    if (app_storage_get_blob("settings", RADIO_KEY, fdb_blob_make(&blob, &enabled, sizeof(enabled))) != sizeof(enabled))
        enabled = 0;
    if (xTaskCreate(service_task, "wifi_service", 6144, (void *)(intptr_t)(enabled == 1), 4, NULL) == pdPASS)
        return ESP_OK;
fail:
    if (s_wifi_service_ctx.results) vQueueDelete(s_wifi_service_ctx.results);
    if (s_wifi_service_ctx.requests) vQueueDelete(s_wifi_service_ctx.requests);
    if (s_wifi_service_ctx.ready) vEventGroupDelete(s_wifi_service_ctx.ready);
    if (s_wifi_service_ctx.operations) vSemaphoreDelete(s_wifi_service_ctx.operations);
    s_wifi_service_ctx.requests = NULL; s_wifi_service_ctx.results = NULL; s_wifi_service_ctx.ready = NULL; s_wifi_service_ctx.operations = NULL;
    return ESP_ERR_NO_MEM;
}
