/*
 * NomadCast — Application Manager Implementation
 *
 * Adapted from EPOS/Zephyr (epos_app_manager.c) to ESP-IDF + FreeRTOS.
 *
 * Changes from Zephyr original:
 *   - zephyr/kernel.h, zephyr/init.h    → freertos/FreeRTOS.h, freertos/task.h
 *   - zephyr/logging/log.h              → esp_log.h
 *   - LOG_MODULE_REGISTER / LOG_*       → static const char *TAG / ESP_LOG*
 *   - __ASSERT / __ASSERT_NO_MSG        → assert
 *   - SYS_INIT(..., POST_KERNEL, ...)   → explicit app_manager_init() call
 *   - All app-management logic unchanged
 */

#include <assert.h>
#include <string.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "app_manager.h"
#include "sd_access_guard.h"

static const char *TAG = "app_mgr";

#define MAX_APPS        32
#define INVALID_APP_ID  0xFF

static void async_app_start(lv_timer_t *timer);
static void async_app_close(lv_timer_t *timer);
static __attribute__((unused)) void transition_app_to_ui_hidden(application_t *app);
static __attribute__((unused)) void transition_app_to_ui_visible(application_t *app);

typedef struct {
    SemaphoreHandle_t mutex;
    application_t *apps[MAX_APPS];
    uint8_t num_apps;
    uint8_t num_visible_apps;
    uint8_t current_app;
    lv_obj_t *root_obj;
    lv_group_t *group_obj;
    on_app_manager_close_fn close_cb_func;
    lv_timer_t *async_app_start_timer;
    lv_timer_t *async_app_close_timer;
    bool screen_is_on;
    bool force_close;
    lv_obj_t *idle_screen;
} app_manager_ctx_t;

static app_manager_ctx_t s_app_ctx = {
    .screen_is_on = true,
};

/* ========================================================================
 * Async start/close (LVGL timers, platform-agnostic)
 * ======================================================================== */

static void async_app_start(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    if (sd_access_guard_is_blocked()) { app_manager_delete(); return; }
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    if (s_app_ctx.current_app >= s_app_ctx.num_apps) {
        xSemaphoreGive(s_app_ctx.mutex); return;
    }
    ESP_LOGI(TAG, "Start app id=%d", s_app_ctx.current_app);

    application_t *app = s_app_ctx.apps[s_app_ctx.current_app];
    assert(s_app_ctx.screen_is_on);
    app->current_state = APP_STATE_UI_VISIBLE;

    /* Release lock before calling app code to avoid deadlock */
    xSemaphoreGive(s_app_ctx.mutex);
    app->start_func(s_app_ctx.root_obj, s_app_ctx.group_obj);
}

static void async_app_close(lv_timer_t *timer)
{
    lv_timer_pause(timer);
    if (sd_access_guard_is_blocked()) return;
    uint8_t id = s_app_ctx.current_app;
    if (id < s_app_ctx.num_apps && !s_app_ctx.force_close &&
        s_app_ctx.apps[id]->back_func && s_app_ctx.apps[id]->back_func()) return;
    s_app_ctx.force_close = false;
    app_manager_delete();
    if (s_app_ctx.close_cb_func) s_app_ctx.close_cb_func();
}

/* ========================================================================
 * UI visibility transitions
 * ======================================================================== */

static __attribute__((unused)) void transition_app_to_ui_hidden(application_t *app)
{
    if (app && app->current_state == APP_STATE_UI_VISIBLE) {
        app->current_state = APP_STATE_UI_HIDDEN;
        ESP_LOGD(TAG, "App '%s' UI now hidden", app->name);

        if (app->ui_unavailable_func) {
            app->ui_unavailable_func();
        }
    }
}

static __attribute__((unused)) void transition_app_to_ui_visible(application_t *app)
{
    if (app && app->current_state == APP_STATE_UI_HIDDEN) {
        app->current_state = APP_STATE_UI_VISIBLE;
        ESP_LOGD(TAG, "App '%s' UI now visible", app->name);

        if (app->ui_available_func) {
            app->ui_available_func();
        }
    }
}

/* ========================================================================
 * Public API
 * ======================================================================== */

int app_manager_show(on_app_manager_close_fn close_cb, lv_obj_t *root,
                     lv_group_t *group, const char *app_name)
{
    if (sd_access_guard_is_blocked()) return -1;
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    if (s_app_ctx.current_app != INVALID_APP_ID) {
        xSemaphoreGive(s_app_ctx.mutex); return -1;
    }
    bool app_found = false;
    s_app_ctx.close_cb_func = close_cb;
    s_app_ctx.root_obj = root;
    s_app_ctx.group_obj = group;

    if (app_name != NULL) {
        for (int i = 0; i < s_app_ctx.num_apps; i++) {
            if (strcmp(s_app_ctx.apps[i]->name, app_name) == 0) {
                s_app_ctx.current_app = i;
                app_found = true;
                lv_timer_reset(s_app_ctx.async_app_start_timer);
                lv_timer_resume(s_app_ctx.async_app_start_timer);
                break;
            }
        }
    }
    xSemaphoreGive(s_app_ctx.mutex);

    ESP_LOGI(TAG, "show: %s → %s", app_name ? app_name : "(null)", app_found ? "found" : "not found");
    return app_found ? 0 : -1;
}

void app_manager_delete(void)
{
    lv_timer_pause(s_app_ctx.async_app_start_timer);
    lv_timer_pause(s_app_ctx.async_app_close_timer);
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    if (s_app_ctx.current_app < s_app_ctx.num_apps) {
        uint8_t id = s_app_ctx.current_app;
        bool started = s_app_ctx.apps[id]->current_state != APP_STATE_STOPPED;
        s_app_ctx.apps[id]->current_state = APP_STATE_STOPPED;
        s_app_ctx.current_app = INVALID_APP_ID;
        xSemaphoreGive(s_app_ctx.mutex);
        if (started) {
            lv_obj_t *screen = lv_screen_active();
            lv_screen_load(s_app_ctx.idle_screen);
            s_app_ctx.apps[id]->stop_func();
            /* Startup may fail before a navigator adopts its first screen. */
            if (screen != s_app_ctx.idle_screen && lv_obj_is_valid(screen)) lv_obj_delete(screen);
        }
        return;
    }
    xSemaphoreGive(s_app_ctx.mutex);
}

void app_manager_add_application(application_t *app)
{
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    assert(s_app_ctx.num_apps < MAX_APPS);

    app->current_state = APP_STATE_STOPPED;
    s_app_ctx.apps[s_app_ctx.num_apps] = app;
    s_app_ctx.num_apps++;

    if (!app->hidden) {
        app->private_list_index = s_app_ctx.num_visible_apps;
        s_app_ctx.num_visible_apps++;
    }
    xSemaphoreGive(s_app_ctx.mutex);
}

void app_manager_exit_app(void)
{
    if (sd_access_guard_is_blocked()) return;
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    lv_timer_reset(s_app_ctx.async_app_close_timer);
    lv_timer_resume(s_app_ctx.async_app_close_timer);
    xSemaphoreGive(s_app_ctx.mutex);
}

void app_manager_close(void)
{
    s_app_ctx.force_close = true;
    app_manager_exit_app();
}

void app_manager_app_close_request(application_t *app)
{
    (void)app;
    app_manager_exit_app();
}

int app_manager_get_num_apps(void)
{
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    int n = s_app_ctx.num_apps;
    xSemaphoreGive(s_app_ctx.mutex);
    return n;
}

application_t *app_manager_get_app(int index)
{
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    application_t *app = (index >= 0 && index < s_app_ctx.num_apps) ? s_app_ctx.apps[index] : NULL;
    xSemaphoreGive(s_app_ctx.mutex);
    return app;
}

app_state_t app_manager_get_app_state(application_t *app)
{
    assert(app != NULL);
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    app_state_t s = app->current_state;
    xSemaphoreGive(s_app_ctx.mutex);
    return s;
}

bool app_manager_is_app_running(void)
{
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    bool running = s_app_ctx.current_app < s_app_ctx.num_apps;
    xSemaphoreGive(s_app_ctx.mutex);
    return running;
}

const char *app_manager_get_current_app_name(void)
{
    xSemaphoreTake(s_app_ctx.mutex, portMAX_DELAY);
    const char *name = NULL;
    if (s_app_ctx.current_app < s_app_ctx.num_apps && s_app_ctx.apps[s_app_ctx.current_app] != NULL) {
        name = s_app_ctx.apps[s_app_ctx.current_app]->name;
    }
    xSemaphoreGive(s_app_ctx.mutex);
    return name;
}

esp_err_t app_manager_init(void)
{
    if (s_app_ctx.mutex) return ESP_OK;
    s_app_ctx.mutex = xSemaphoreCreateMutex();
    s_app_ctx.async_app_start_timer = lv_timer_create(async_app_start, 1, NULL);
    s_app_ctx.async_app_close_timer = lv_timer_create(async_app_close, 1, NULL);
    if (!s_app_ctx.mutex || !s_app_ctx.async_app_start_timer || !s_app_ctx.async_app_close_timer) {
        if (s_app_ctx.mutex) vSemaphoreDelete(s_app_ctx.mutex);
        if (s_app_ctx.async_app_start_timer) lv_timer_delete(s_app_ctx.async_app_start_timer);
        if (s_app_ctx.async_app_close_timer) lv_timer_delete(s_app_ctx.async_app_close_timer);
        memset(&s_app_ctx, 0, sizeof(s_app_ctx));
        return ESP_ERR_NO_MEM;
    }
    lv_timer_pause(s_app_ctx.async_app_start_timer);
    lv_timer_pause(s_app_ctx.async_app_close_timer);
    s_app_ctx.idle_screen = lv_screen_active();
    s_app_ctx.current_app = INVALID_APP_ID;
    s_app_ctx.screen_is_on = true;
    ESP_LOGI(TAG, "Initialized (max %d apps)", MAX_APPS);
    return ESP_OK;
}
