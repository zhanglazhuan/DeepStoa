/* GitHub Release OTA orchestration. Network/flash workers never call LVGL.
 * Results cross a queue; all UI state and callbacks belong to the LVGL thread. */
#include "ota.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"
#include "flash_store.h"
#include "wifi_manager.h"
#include "battery.h"

static const char *TAG = "ota";
#define WORKER_STACK 12288
#define BOOT_VERIFY_US (15LL * 1000000)
typedef enum { JOB_CHECK, JOB_INSTALL } job_kind_t;
typedef struct {
    job_kind_t kind;
    char url[OTA_URL_LEN];
    ota_update_info_t info;
    ota_check_cb_t callback;
    void *user_data;
    int delay_ms;
    ota_check_result_t check_result;
    esp_err_t result;
    char error[128];
} ota_job_t;

typedef struct {
    QueueHandle_t results;
    lv_timer_t *poll;
    ota_job_t *active;
    ota_state_t state;
    ota_update_info_t pending;
    bool has_pending;
    char error[128];
    char device_id[13];
    bool boot_pending;
    bool system_ready;
    int64_t confirm_after_us;
} ota_ctx_t;

static ota_ctx_t s_ota_ctx;
static atomic_int s_progress;
static atomic_bool s_verifying;

static bool valid_url(const char *url)
{
    if (!url) return false;
    size_t length = strnlen(url, OTA_URL_LEN);
    return length > 8 && length < OTA_URL_LEN && strncmp(url, "https://", 8) == 0;
}

static void set_error(const char *text)
{
    snprintf(s_ota_ctx.error, sizeof(s_ota_ctx.error), "%s", text ? text : "");
}

static bool clock_ready(void)
{
    // The existing time service owns SNTP. Read libc's thread-safe system clock;
    // never initialize a second SNTP client or disable certificate verification.
    for (int i = 0; i < 200; ++i) {
        if (time(NULL) >= 1704067200) return true;
        if (!wifi_is_connected()) return false;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

static void progress_changed(int percent, bool verifying, void *user_data)
{
    (void)user_data;
    atomic_store(&s_progress, percent);
    atomic_store(&s_verifying, verifying);
    /* The device can run FreeRTOS on one core. A cached network stream and
     * flash writes must not keep the lower-priority UI task from polling. */
    vTaskDelay(1);
}

static void worker(void *arg)
{
    ota_job_t *job = arg;
    if (job->delay_ms > 0) vTaskDelay(pdMS_TO_TICKS(job->delay_ms));
    job->result = ESP_FAIL;
    if (!wifi_is_connected()) {
        job->check_result = OTA_CHECK_ERR_OFFLINE;
        snprintf(job->error, sizeof(job->error), "Wi-Fi is not connected");
    } else if (!clock_ready()) {
        job->check_result = OTA_CHECK_ERR_TIME;
        snprintf(job->error, sizeof(job->error), "Device time is not set. Connect to sync time");
    } else if (job->kind == JOB_CHECK) {
        job->result = ota_transport_manifest_fetch(job->url, &job->info);
        if (job->result == ESP_OK) {
            unsigned version[3];
            if (!ota_transport_version_parse(ota_running_version(), version)) {
                job->check_result = OTA_CHECK_ERR_PARSE;
                snprintf(job->error, sizeof(job->error), "Current firmware version must be x.y.z");
            } else {
                job->check_result = ota_transport_version_compare(job->info.version, ota_running_version()) > 0
                    ? OTA_CHECK_UPDATE_AVAILABLE : OTA_CHECK_UP_TO_DATE;
            }
        } else {
            job->check_result = job->result == ESP_ERR_INVALID_ARG ? OTA_CHECK_ERR_PARSE : OTA_CHECK_ERR_NETWORK;
            snprintf(job->error, sizeof(job->error), "%s",
                     job->check_result == OTA_CHECK_ERR_PARSE ? "Invalid update manifest or incompatible device"
                                                             : "Cannot fetch Release manifest. Check Wi-Fi and URL");
        }
    } else {
        job->result = ota_transport_download(&job->info, progress_changed, NULL);
        if (job->result != ESP_OK) {
            const char *error = "Download failed. Check Wi-Fi and Release assets";
            if (job->result == ESP_ERR_NO_MEM) error = "Not enough memory to update";
            else if (job->result == ESP_ERR_TIMEOUT) error = "Download stalled. Check network and retry";
            else if (job->result == ESP_ERR_OTA_VALIDATE_FAILED) error = "Firmware integrity or identity check failed";
            else if (job->result == ESP_ERR_INVALID_SIZE) error = "Firmware size mismatch or incomplete download";
            snprintf(job->error, sizeof(job->error), "%s", error);
        }
    }
    // A single in-flight job owns this slot. No worker calls lv_async_call().
    xQueueSend(s_ota_ctx.results, &job, portMAX_DELAY);
    vTaskDelete(NULL);
}

typedef struct {
    char from[OTA_VERSION_LEN];
    char to[OTA_VERSION_LEN];
} attempt_t;

static void remember_attempt(const ota_update_info_t *info)
{
    attempt_t attempt = {0};
    snprintf(attempt.from, sizeof(attempt.from), "%s", ota_running_version());
    snprintf(attempt.to, sizeof(attempt.to), "%s", info->version);
    if (!flash_set_blob("ota", "attempt", &attempt, sizeof(attempt)))
        ESP_LOGW(TAG, "Cannot persist OTA attempt; image is ready but result tracking is unavailable");
}

static void report_attempt(void)
{
    attempt_t attempt = {0};
    if (!flash_get_blob("ota", "attempt", &attempt, sizeof(attempt))) {
        // Read the old service's tracking record once when migrating.
        flash_get_str("ota", "pend_to", attempt.to, sizeof(attempt.to), "");
    }
    attempt.to[sizeof(attempt.to) - 1] = 0;
    attempt.from[sizeof(attempt.from) - 1] = 0;
    if (attempt.to[0]) {
        ESP_LOGI(TAG, "OTA boot result: %s (target=%s running=%s)",
                 strcmp(attempt.to, ota_running_version()) == 0 ? "success" : "rollback",
                 attempt.to, ota_running_version());
        memset(&attempt, 0, sizeof(attempt));
        flash_set_blob("ota", "attempt", &attempt, sizeof(attempt));
        flash_set_str("ota", "pend_to", "");
    }
    // GitHub Release assets are read-only; do not derive a server POST endpoint.
}

void ota_reject_pending_boot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (running && esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGE(TAG, "Startup failed: rolling back the trial firmware");
        esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP_LOGE(TAG, "Rollback request returned: %s", esp_err_to_name(err));
    }
}

static void confirm_boot_if_ready(void)
{
    if (!s_ota_ctx.boot_pending || !s_ota_ctx.system_ready ||
        esp_timer_get_time() < s_ota_ctx.confirm_after_us) return;
    bool healthy = heap_caps_check_integrity_all(true);
    nvs_handle_t handle;
    esp_err_t err = nvs_open("ota", NVS_READWRITE, &handle);
    if (err == ESP_OK) nvs_close(handle);
    else healthy = false;
    if (!healthy) {
        ota_reject_pending_boot();
        return;
    }
    err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot confirm trial firmware: %s", esp_err_to_name(err));
        ota_reject_pending_boot();
        return;
    }
    s_ota_ctx.boot_pending = false;
    ESP_LOGI(TAG, "Startup self-test PASS: firmware confirmed");
    report_attempt();
}

static void poll_results(lv_timer_t *timer)
{
    (void)timer;
    ota_job_t *job = NULL;
    if (xQueueReceive(s_ota_ctx.results, &job, 0) == pdTRUE) {
        s_ota_ctx.active = NULL;
        set_error(job->error);
        if (job->kind == JOB_CHECK) {
            s_ota_ctx.state = OTA_IDLE;
            s_ota_ctx.has_pending = job->check_result == OTA_CHECK_UPDATE_AVAILABLE;
            if (s_ota_ctx.has_pending) s_ota_ctx.pending = job->info;
            if (job->callback)
                job->callback(job->check_result, s_ota_ctx.has_pending ? &job->info : NULL, job->user_data);
        } else if (job->result == ESP_OK) {
            remember_attempt(&job->info);
            s_ota_ctx.pending = job->info;
            s_ota_ctx.has_pending = true;
            s_ota_ctx.state = OTA_READY;
            atomic_store(&s_progress, 100);
        } else {
            s_ota_ctx.state = OTA_FAILED;
            ESP_LOGE(TAG, "OTA failed: %s", job->error);
        }
        free(job);
    }
    confirm_boot_if_ready();
}

void ota_init(void)
{
    if (s_ota_ctx.results) return;
    flash_store_init();
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    s_ota_ctx.boot_pending = running && esp_ota_get_state_partition(running, &state) == ESP_OK &&
                            state == ESP_OTA_IMG_PENDING_VERIFY;
    s_ota_ctx.results = xQueueCreate(1, sizeof(ota_job_t *));
    if (s_ota_ctx.results) s_ota_ctx.poll = lv_timer_create(poll_results, 100, NULL);
    if (!s_ota_ctx.results || !s_ota_ctx.poll) {
        if (s_ota_ctx.results) vQueueDelete(s_ota_ctx.results);
        s_ota_ctx.results = NULL;
        set_error("Cannot initialize updater");
        ESP_LOGE(TAG, "%s", s_ota_ctx.error);
        ota_reject_pending_boot();
        return;
    }
    ESP_LOGI(TAG, "Running %s v%s trial=%d", esp_app_get_description()->project_name,
             ota_running_version(), s_ota_ctx.boot_pending);
}

void ota_mark_system_ready(void)
{
    if (!s_ota_ctx.results || s_ota_ctx.system_ready) return;
    s_ota_ctx.system_ready = true;
    s_ota_ctx.confirm_after_us = esp_timer_get_time() + BOOT_VERIFY_US;
    if (!s_ota_ctx.boot_pending) report_attempt();
    else ESP_LOGI(TAG, "System ready; confirming trial image after 15 seconds of UI operation");
}

static bool launch(ota_job_t *job)
{
    if (s_ota_ctx.active || s_ota_ctx.state == OTA_READY || !s_ota_ctx.results) {
        set_error(s_ota_ctx.state == OTA_READY ? "Restart to finish the installed update" : "Updater is busy or unavailable");
        free(job);
        return false;
    }
    s_ota_ctx.active = job;
    set_error("");
    s_ota_ctx.state = job->kind == JOB_CHECK ? OTA_CHECKING : OTA_DOWNLOADING;
    atomic_store(&s_progress, 0);
    atomic_store(&s_verifying, false);
    if (xTaskCreate(worker, "ota_worker", WORKER_STACK, job, 4, NULL) != pdPASS) {
        s_ota_ctx.active = NULL;
        s_ota_ctx.state = job->kind == JOB_CHECK ? OTA_IDLE : OTA_FAILED;
        set_error("Cannot start updater: not enough memory");
        free(job);
        return false;
    }
    return true;
}

static bool start_check(const char *manifest_url, ota_check_cb_t cb, void *user_data, int delay_ms)
{
    const char *url = manifest_url && manifest_url[0] ? manifest_url : OTA_DEFAULT_MANIFEST_URL;
    if (!valid_url(url)) { set_error("Update URL must use HTTPS"); return false; }
    ota_job_t *job = calloc(1, sizeof(*job));
    if (!job) { set_error("Not enough memory to check for updates"); return false; }
    job->kind = JOB_CHECK;
    job->callback = cb;
    job->user_data = user_data;
    job->delay_ms = delay_ms;
    strcpy(job->url, url);
    if (!launch(job)) return false;
    s_ota_ctx.has_pending = false;
    return true;
}

bool ota_check_async(const char *url, ota_check_cb_t cb, void *user_data)
{
    return start_check(url, cb, user_data, 0);
}

void ota_boot_check(const char *url, int delay_ms)
{
    start_check(url, NULL, NULL, delay_ms);
}

void ota_cancel_check_callback(void *user_data)
{
    ota_job_t *job = s_ota_ctx.active;
    if (job && job->kind == JOB_CHECK && job->user_data == user_data) {
        job->callback = NULL;
        job->user_data = NULL;
    }
}

bool ota_install_async(const ota_update_info_t *info)
{
    // These APIs are called on the UI thread; workers never read mutable UI state.
    if (s_ota_ctx.active || s_ota_ctx.state == OTA_READY) {
        set_error("Updater is busy or a restart is pending");
        return false;
    }
    if (!info || !valid_url(info->url) || !memchr(info->version, 0, sizeof(info->version)) ||
        ota_transport_version_compare(info->version, ota_running_version()) <= 0) {
        set_error("Invalid firmware metadata or version");
        s_ota_ctx.state = OTA_FAILED;
        return false;
    }
    int minimum = info->min_battery > 0 ? info->min_battery : 30;
    bool charging = battery_charging_is_known() && battery_is_charging();
    if (!charging && battery_get_percent() < minimum) {
        set_error("Charge the battery before updating");
        s_ota_ctx.state = OTA_FAILED;
        return false;
    }
    if (s_ota_ctx.boot_pending) {
        set_error("Startup verification is still running. Please retry");
        s_ota_ctx.state = OTA_FAILED;
        return false;
    }
    if (!wifi_is_connected()) {
        set_error("Wi-Fi is not connected");
        s_ota_ctx.state = OTA_FAILED;
        return false;
    }
    ota_job_t *job = calloc(1, sizeof(*job));
    if (!job) {
        set_error("Not enough memory to update");
        s_ota_ctx.state = OTA_FAILED;
        return false;
    }
    job->kind = JOB_INSTALL;
    job->info = *info;
    if (!launch(job)) return false;
    s_ota_ctx.pending = *info;
    s_ota_ctx.has_pending = true;
    return true;
}

const ota_update_info_t *ota_get_pending(void) { return s_ota_ctx.has_pending ? &s_ota_ctx.pending : NULL; }
void ota_clear_pending(void) { if (s_ota_ctx.state != OTA_READY) s_ota_ctx.has_pending = false; }
ota_state_t ota_get_state(void)
{
    return s_ota_ctx.state == OTA_DOWNLOADING && atomic_load(&s_verifying) ? OTA_VERIFYING : s_ota_ctx.state;
}
int ota_get_progress(void) { return atomic_load(&s_progress); }
const char *ota_get_error(void) { return s_ota_ctx.error; }
const char *ota_running_version(void) { return esp_app_get_description()->version; }

const char *ota_device_id(void)
{
    if (!s_ota_ctx.device_id[0]) {
        uint8_t mac[6] = {0};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(s_ota_ctx.device_id, sizeof(s_ota_ctx.device_id), "%02x%02x%02x%02x%02x%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    return s_ota_ctx.device_id;
}

void ota_apply_and_reboot(void)
{
    if (s_ota_ctx.state != OTA_READY) return;
    ESP_LOGI(TAG, "Rebooting into verified firmware");
    esp_restart();
}
