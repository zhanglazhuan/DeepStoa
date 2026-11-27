#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "ota_transport.h"
#include "cJSON.h"

#define CONNECTED BIT0
static const char *TAG = "t_ota";
static EventGroupHandle_t wifi_events;
static QueueHandle_t commands;
typedef enum { CMD_STATUS, CMD_CHECK, CMD_UPDATE, CMD_REBOOT, CMD_WIFI } command_t;
typedef struct { command_t command; char url[TEST_URL_MAX]; } request_t;

static void print_status(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    esp_err_t err = run ? esp_ota_get_state_partition(run, &state) : ESP_FAIL;
    ESP_LOGI(TAG, "version=%s project=%s running=%s boot=%s image_state=%d state_query=%s heap_internal=%u",
             esp_app_get_description()->version, esp_app_get_description()->project_name,
             run ? run->label : "?", boot ? boot->label : "?", (int)state, esp_err_to_name(err),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static void remember_target(const char *version)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("t_ota", NVS_READWRITE, &nvs);
    if (err != ESP_OK) { ESP_LOGW(TAG, "Cannot record upgrade target: %s", esp_err_to_name(err)); return; }
    err = nvs_set_str(nvs, "target", version);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err != ESP_OK) ESP_LOGW(TAG, "Target tracking failed: %s", esp_err_to_name(err));
}

static void report_previous_attempt(void)
{
    nvs_handle_t nvs;
    if (nvs_open("t_ota", NVS_READWRITE, &nvs) != ESP_OK) return;
    char target[32];
    size_t len = sizeof(target);
    if (nvs_get_str(nvs, "target", target, &len) == ESP_OK && target[0]) {
        const char *running = esp_app_get_description()->version;
        if (strcmp(running, target) == 0) ESP_LOGI(TAG, "BOOT_TARGET_REACHED: v%s", target);
        else {
            const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
            esp_app_desc_t desc;
            if (invalid && esp_ota_get_partition_description(invalid, &desc) == ESP_OK &&
                memchr(desc.version, 0, sizeof(desc.version)) && strcmp(desc.version, target) == 0)
                ESP_LOGI(TAG, "ROLLBACK_PASS: rejected v%s, restored v%s", target, running);
            else ESP_LOGW(TAG, "Target v%s not running (current=%s)", target, running);
        }
        nvs_erase_key(nvs, "target");
        nvs_commit(nvs);
    }
    nvs_close(nvs);
}

static bool confirm_first_boot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (!running) return false;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY)
        return true;
#ifdef T_OTA_FAIL_SELFTEST
    ESP_LOGW(TAG, "SELFTEST_FAIL intentional: rejecting this OTA image");
    esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
    ESP_LOGE(TAG, "Rollback request failed: %s", esp_err_to_name(err));
    return false;
#else
    ESP_LOGI(TAG, "PENDING_VERIFY: %ds self-test before confirmation", CONFIG_T_OTA_SELFTEST_SECONDS);
    bool healthy = true;
    for (int i = 0; i < CONFIG_T_OTA_SELFTEST_SECONDS; ++i) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (!heap_caps_check_integrity_all(true)) healthy = false;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("t_ota", NVS_READWRITE, &nvs);
    if (err == ESP_OK) nvs_close(nvs);
    else healthy = false;
    if (!healthy) {
        ESP_LOGE(TAG, "SELFTEST_FAIL: heap/NVS diagnostics");
        esp_ota_mark_app_invalid_rollback_and_reboot();
        return false;
    }
    err = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "SELFTEST_%s: confirm=%s", err == ESP_OK ? "PASS" : "FAIL", esp_err_to_name(err));
    return err == ESP_OK;
#endif
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(wifi_events, CONNECTED);
        const wifi_event_sta_disconnected_t *event = data;
        ESP_LOGW(TAG, "Wi-Fi disconnected: reason=%u; reconnecting", event->reason);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "Wi-Fi ready: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(wifi_events, CONNECTED);
    }
}

static void init_wifi(void)
{
    char ssid[33] = {0}, password[65] = {0};
    size_t ssid_len = sizeof(ssid), password_len = sizeof(password);
    nvs_handle_t nvs;
    esp_err_t stored = nvs_open("t_ota_wifi", NVS_READONLY, &nvs);
    if (stored == ESP_OK) {
        stored = nvs_get_str(nvs, "ssid", ssid, &ssid_len);
        if (stored == ESP_OK) stored = nvs_get_str(nvs, "password", password, &password_len);
        nvs_close(nvs);
    }
    if (stored != ESP_OK || !ssid[0]) {
        ESP_LOGW(TAG, "Configure Wi-Fi over serial: wifi {\"ssid\":\"...\",\"password\":\"...\"}");
        return;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    if (!netif) { ESP_LOGE(TAG, "Cannot create Wi-Fi netif"); return; }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, ssid, strlen(ssid));
    memcpy(config.sta.password, password, strlen(password));
    config.sta.pmf_cfg.capable = true;
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    esp_err_t config_err = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (config_err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi configuration rejected: %s; use wifi JSON to replace it", esp_err_to_name(config_err));
        return;
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));
}

static void configure_wifi(const char *json)
{
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    const cJSON *password = cJSON_GetObjectItemCaseSensitive(root, "password");
    if (!cJSON_IsString(ssid) || !cJSON_IsString(password) ||
        !ssid->valuestring[0] || strlen(ssid->valuestring) > 32 || strlen(password->valuestring) > 64) {
        ESP_LOGE(TAG, "Invalid Wi-Fi JSON (SSID 1-32 bytes; password 0-64 bytes)");
        cJSON_Delete(root); return;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("t_ota_wifi", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, "ssid", ssid->valuestring);
        if (err == ESP_OK) err = nvs_set_str(nvs, "password", password->valuestring);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    cJSON_Delete(root);
    if (err != ESP_OK) { ESP_LOGE(TAG, "Wi-Fi save failed: %s", esp_err_to_name(err)); return; }
    ESP_LOGI(TAG, "Wi-Fi configuration saved to device NVS; rebooting");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

static bool network_ready(void)
{
    static bool time_synced;
    if (!(xEventGroupGetBits(wifi_events) & CONNECTED)) {
        ESP_LOGE(TAG, "Wi-Fi has no IP; retry after connection"); return false;
    }
    if (time_synced) return true;
    // TLS certificate validity needs a real clock; never disable verification.
    esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(20000));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SNTP time sync failed: %s", esp_err_to_name(err)); return false;
    }
    time_synced = true;
    return true;
}

static void command_worker(void *arg)
{
    (void)arg;
    test_manifest_t pending = {0};
    bool has_pending = false, ready = false;
    request_t request;
    while (xQueueReceive(commands, &request, portMAX_DELAY) == pdTRUE) {
        if (request.command == CMD_WIFI) {
            configure_wifi(request.url);
        } else if (request.command == CMD_STATUS) {
            print_status();
            ESP_LOGI(TAG, "pending=%s ready=%s", has_pending ? pending.version : "none", ready ? "YES" : "NO");
        } else if (request.command == CMD_REBOOT) {
            if (!ready) { ESP_LOGW(TAG, "No verified update ready; reboot ignored"); continue; }
            ESP_LOGI(TAG, "Rebooting into verified update");
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        } else if (ready) {
            ESP_LOGW(TAG, "Update already ready; use status or reboot");
        } else if (request.command == CMD_CHECK) {
            has_pending = false;
            if (!network_ready()) continue;
            esp_err_t err = test_manifest_fetch(request.url, &pending);
            if (err != ESP_OK) { ESP_LOGE(TAG, "CHECK_FAIL: %s", esp_err_to_name(err)); continue; }
            const char *running = esp_app_get_description()->version;
            unsigned parts[3];
            if (!test_version_parse(running, parts)) { ESP_LOGE(TAG, "Running version is not x.y.z"); continue; }
            has_pending = test_version_compare(pending.version, running) > 0;
            ESP_LOGI(TAG, "%s: running=%s remote=%s bytes=%" PRIu32,
                     has_pending ? "UPDATE_AVAILABLE" : "UP_TO_DATE", running, pending.version, pending.size);
        } else if (request.command == CMD_UPDATE) {
            if (!has_pending) { ESP_LOGW(TAG, "Run check first; no newer validated manifest cached"); continue; }
            if (!network_ready()) continue;
            esp_err_t err = test_ota_download(&pending);
            if (err == ESP_OK) {
                ready = true;
                remember_target(pending.version);
            } else ESP_LOGE(TAG, "UPDATE_FAIL: %s; running image unchanged", esp_err_to_name(err));
        }
    }
    vTaskDelete(NULL);
}

static void help(void)
{
    puts("Commands: status | check [https://.../manifest.json] | update | reboot | help");
    puts("Configure Wi-Fi and reboot: wifi {\"ssid\":\"...\",\"password\":\"...\"}");
}

void app_main(void)
{
    print_status();
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) { ESP_LOGE(TAG, "NVS init failed: %s (not erasing existing data)", esp_err_to_name(err)); return; }
    if (!confirm_first_boot()) return;
    report_previous_attempt();
    wifi_events = xEventGroupCreate();
    commands = xQueueCreate(4, sizeof(request_t));
    if (!wifi_events || !commands) { ESP_LOGE(TAG, "Not enough memory for test commands"); return; }
    init_wifi();
    if (xTaskCreate(command_worker, "ota_commands", 12288, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Cannot create OTA worker"); return;
    }
    setvbuf(stdin, NULL, _IONBF, 0);
    help();
    char line[TEST_URL_MAX + 16];
    size_t used = 0;
    bool overflow = false;
    while (true) {
        int ch = getchar();
        if (ch == EOF) { clearerr(stdin); vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        if (ch == '\r' || ch == '\n') {
            line[used] = 0;
            if (overflow) puts("Command too long");
            else if (used) {
                request_t req = {0};
                bool valid = true;
                if (strcmp(line, "status") == 0) req.command = CMD_STATUS;
                else if (strcmp(line, "update") == 0) req.command = CMD_UPDATE;
                else if (strcmp(line, "reboot") == 0) req.command = CMD_REBOOT;
                else if (strncmp(line, "wifi ", 5) == 0) {
                    req.command = CMD_WIFI;
                    if (strlen(line + 5) >= sizeof(req.url)) valid = false;
                    else strcpy(req.url, line + 5);
                } else if (strcmp(line, "check") == 0 || strncmp(line, "check ", 6) == 0) {
                    req.command = CMD_CHECK;
                    const char *url = used > 5 ? line + 6 : CONFIG_T_OTA_MANIFEST_URL;
                    if (strlen(url) >= sizeof(req.url) || strncmp(url, "https://", 8) != 0) valid = false;
                    else strcpy(req.url, url);
                } else { valid = false; help(); }
                if (valid && xQueueSend(commands, &req, 0) != pdTRUE) puts("Command queue full; wait for current request");
                else if (!valid) puts("Command not queued");
            }
            used = 0; overflow = false;
        } else if (ch == 8 || ch == 127) { if (used) --used; }
        else if (ch >= 32 && ch != 127) { // Preserve UTF-8 bytes in Wi-Fi JSON.
            if (used + 1 < sizeof(line)) line[used++] = (char)ch;
            else overflow = true;
        }
    }
}
