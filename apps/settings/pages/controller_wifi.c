#include <string.h>
#include <stdio.h>

#include <lvgl.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "settings_app.h"
#include "settings_model.h"
#include "settings_view.h"
#include "view_wifi.h"
#include "controller_wifi.h"
#include "wifi_manager.h"
#include "wifi_service.h"
#include "wifi_store.h"

static const char *TAG = "settings_ctrl_wifi";

typedef wifi_operation_t wifi_req_op_t;
#define REQ_ENABLE WIFI_OP_ENABLE
#define REQ_DISABLE WIFI_OP_DISABLE
#define REQ_SCAN WIFI_OP_SCAN
#define REQ_CONNECT WIFI_OP_CONNECT
#define REQ_DISCONNECT WIFI_OP_DISCONNECT
#define REQ_FORGET WIFI_OP_FORGET

/* 扫描完自动连"信号最强的已知网络"。
 * 只在当前没连上时做 —— 手动点"重新扫描"不该把用户从当前网络上踢走。
 * 这比"只重连最后一个"实用：从家里到公司会自己切过去。 */
static void auto_connect_best_known(settings_model_wifi_t *w);

typedef struct {
    SettingsApp *app;
    lv_timer_t *status_timer;
    bool follow_service;
    uint32_t generation;
} settings_wifi_ctx_t;

static settings_wifi_ctx_t s_settings_wifi_ctx;

/* ── LVGL 线程：把结果落到 model 并刷新 UI ─────────────────────────── */

static void refresh_ui(void)
{
    if (!s_settings_wifi_ctx.app || !s_settings_wifi_ctx.app->view) return;
    settings_view_wifi_update_visibility(s_settings_wifi_ctx.app);
    settings_view_wifi_update_connected(s_settings_wifi_ctx.app);
    settings_view_wifi_update_scanned_list(s_settings_wifi_ctx.app);
}

static void apply_result_cb(void *arg)
{
    const wifi_service_result_t *result = arg;
    if (!s_settings_wifi_ctx.app || !s_settings_wifi_ctx.app->model || result->token != s_settings_wifi_ctx.generation) return;
    settings_model_wifi_t *w = &s_settings_wifi_ctx.app->model->wifi;

    w->busy = false;
    w->busy_text[0] = '\0';
    snprintf(w->last_error, sizeof(w->last_error), "%s", result->error == ESP_OK ? "" : "Wi-Fi operation failed. Please retry.");

    switch (result->operation) {
    case REQ_ENABLE:
        w->enabled = wifi_manager_is_radio_on();
        w->state = wifi_is_connected() ? WIFI_UI_CONNECTED : WIFI_UI_DISCONNECTED;
        if (wifi_is_connected()) wifi_get_info(&w->current);
        /* Radio preference and automatic connection are owned by wifi_service. */

        break;

    case REQ_DISABLE:
        w->enabled       = wifi_manager_is_radio_on();
        w->state         = WIFI_UI_DISCONNECTED;
        w->scanned_count = 0;
        memset(&w->current, 0, sizeof(w->current));

        break;

    case REQ_SCAN:
        w->scanned_count = 0;
        for (uint16_t i = 0; i < result->found && w->scanned_count < WIFI_SCAN_MAX; i++) {
            const wifi_ap_record_t *r = &result->records[i];
            if (r->ssid[0] == '\0') continue;              /* 隐藏 SSID，跳过 */

            /* 同名 AP（多个 band / mesh 节点）只留信号最强的那个 */
            bool dup = false;
            for (uint8_t k = 0; k < w->scanned_count; k++) {
                if (strcmp(w->scanned[k].ssid, (const char *)r->ssid) == 0) {
                    if (r->rssi > w->scanned[k].rssi) {
                        w->scanned[k].rssi    = r->rssi;
                        w->scanned[k].channel = r->primary;
                    }
                    dup = true;
                    break;
                }
            }
            if (dup) continue;

            wifi_scan_entry_t *e = &w->scanned[w->scanned_count++];
            snprintf(e->ssid, sizeof(e->ssid), "%s", (const char *)r->ssid);
            e->rssi    = r->rssi;
            e->channel = r->primary;
            e->secured = (r->authmode != WIFI_AUTH_OPEN);
        }
        ESP_LOGI(TAG, "scan done: %u APs", w->scanned_count);
        auto_connect_best_known(w);
        break;

    case REQ_CONNECT:
        if ((result->error == ESP_OK)) {
            w->state = WIFI_UI_CONNECTED;
            wifi_get_info(&w->current);
        } else {
            w->state = WIFI_UI_DISCONNECTED;
            memset(&w->current, 0, sizeof(w->current));
        }
        break;

    case REQ_DISCONNECT:
    case REQ_FORGET:
        w->state = WIFI_UI_DISCONNECTED;
        memset(&w->current, 0, sizeof(w->current));
        break;
    }

    refresh_ui();
}

/* ── 请求入队 ─────────────────────────────────────────────────────── */

static void submit(wifi_req_op_t op, const char *ssid, const char *pwd,
                   const char *busy_text)
{
    if (!s_settings_wifi_ctx.app || !s_settings_wifi_ctx.app->model) return;
    settings_model_wifi_t *w = &s_settings_wifi_ctx.app->model->wifi;

    if (w->busy) {
        ESP_LOGW(TAG, "busy, ignoring op=%d", (int)op);
        return;
    }

    if (wifi_service_submit(op, s_settings_wifi_ctx.generation, ssid, pwd) != ESP_OK) {
        snprintf(w->last_error, sizeof(w->last_error), "Wi-Fi request queue is busy");
        refresh_ui();
        return;
    }

    w->busy = true;
    snprintf(w->busy_text, sizeof(w->busy_text), "%s", busy_text ? busy_text : "");
    w->last_error[0] = '\0';
    refresh_ui();
}

/* ── 对外接口 ─────────────────────────────────────────────────────── */

void settings_controller_wifi_set_enabled(bool on)
{
    submit(on ? REQ_ENABLE : REQ_DISABLE, NULL, NULL,
           on ? "Turning on..." : "Turning off...");
}

void settings_controller_wifi_toggle(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    settings_controller_wifi_set_enabled(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

void settings_controller_wifi_scan(void)
{
    if (!s_settings_wifi_ctx.app || !s_settings_wifi_ctx.app->model || !s_settings_wifi_ctx.app->model->wifi.enabled) return;
    submit(REQ_SCAN, NULL, NULL, "Scanning...");
}

void settings_controller_wifi_connect(const char *ssid, const char *password)
{
    if (!s_settings_wifi_ctx.app || !s_settings_wifi_ctx.app->model || !ssid) return;

    settings_model_wifi_t *w = &s_settings_wifi_ctx.app->model->wifi;
    snprintf(w->pending_ssid, sizeof(w->pending_ssid), "%s", ssid);
    w->state = WIFI_UI_CONNECTING;
    snprintf(w->current.ssid, sizeof(w->current.ssid), "%s", ssid);

    submit(REQ_CONNECT, ssid, password, "Connecting...");
}

void settings_controller_wifi_disconnect(void)
{
    submit(REQ_DISCONNECT, NULL, NULL, "Disconnecting...");
}

void settings_controller_wifi_forget(const char *ssid)
{
    submit(REQ_FORGET, ssid, NULL, "Forgetting...");
}

/* 扫描结果里挑一个"已保存 + 允许自动连 + 信号最强"的连过去 */
static void auto_connect_best_known(settings_model_wifi_t *w)
{
    if (!w->enabled) return;
    if (w->state != WIFI_UI_DISCONNECTED) return;   /* 已连上就别打扰 */

    const wifi_cred_t *best = NULL;
    int8_t best_rssi = -128;

    for (uint8_t i = 0; i < w->scanned_count; i++) {
        const wifi_cred_t *c = wifi_store_find(w->scanned[i].ssid);
        if (!c || !c->auto_connect) continue;
        if (w->scanned[i].rssi <= best_rssi) continue;
        best      = c;
        best_rssi = w->scanned[i].rssi;
    }
    if (!best) return;

    ESP_LOGI(TAG, "auto-connect to known \"%s\" (%d dBm)", best->ssid, best_rssi);
    w->busy = false;   /* submit() 会查 busy，这里是紧接着扫描完的链式调用 */
    settings_controller_wifi_connect(best->ssid, best->password);
}

bool settings_controller_wifi_busy(void)
{
    return (s_settings_wifi_ctx.app && s_settings_wifi_ctx.app->model) ? s_settings_wifi_ctx.app->model->wifi.busy : false;
}

bool settings_controller_wifi_is_saved(const char *ssid)
{
    if (!ssid || ssid[0] == '\0') return false;

    char saved_ssid[WIFI_SSID_MAX] = {0};
    char saved_pwd[WIFI_PWD_MAX]   = {0};
    if (wifi_get_config(saved_ssid, sizeof(saved_ssid),
                        saved_pwd, sizeof(saved_pwd)) != ESP_OK) {
        return false;
    }
    return (saved_ssid[0] != '\0') && (strcmp(saved_ssid, ssid) == 0);
}

/* ── 生命周期 ─────────────────────────────────────────────────────── */

static void sync_service_status(lv_timer_t *timer)
{
    (void)timer;
    wifi_service_result_t result;
    while (wifi_service_try_take_result(&result)) apply_result_cb(&result);
    if (!s_settings_wifi_ctx.app || !s_settings_wifi_ctx.app->model) return;
    settings_model_wifi_t *w = &s_settings_wifi_ctx.app->model->wifi;
    if (w->busy && !s_settings_wifi_ctx.follow_service) return;
    bool busy = wifi_service_busy();
    bool enabled = wifi_manager_is_radio_on();
    int state = wifi_is_connected() ? WIFI_UI_CONNECTED :
                (busy && enabled ? WIFI_UI_CONNECTING : WIFI_UI_DISCONNECTED);
    bool changed = w->enabled != enabled || w->state != state || w->busy != busy;
    s_settings_wifi_ctx.follow_service = busy;
    w->enabled = enabled;
    w->state = state;
    w->busy = busy;
    snprintf(w->busy_text, sizeof(w->busy_text), "%s", busy ? "Connecting..." : "");
    if (wifi_is_connected()) wifi_get_info(&w->current);
    else if (!busy) memset(&w->current, 0, sizeof(w->current));
    if (changed) refresh_ui();
}

void settings_controller_wifi_init(struct SettingsApp *app)
{
    ++s_settings_wifi_ctx.generation;
    s_settings_wifi_ctx.app = app;
    s_settings_wifi_ctx.follow_service = false;
    if (!s_settings_wifi_ctx.status_timer) s_settings_wifi_ctx.status_timer = lv_timer_create(sync_service_status, 500, NULL);
    sync_service_status(NULL);
}

void settings_controller_wifi_deinit(void)
{
    /* Only UI resources belong to Settings; the system owns all network jobs. */
    if (s_settings_wifi_ctx.status_timer) { lv_timer_delete(s_settings_wifi_ctx.status_timer); s_settings_wifi_ctx.status_timer = NULL; }
    s_settings_wifi_ctx.follow_service = false;
    ++s_settings_wifi_ctx.generation;
    s_settings_wifi_ctx.app = NULL;
}
