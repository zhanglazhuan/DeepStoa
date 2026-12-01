/* LVGL port and bounded display mailbox. All panel I/O lives on epd_flush;
 * partial LVGL chunks only modify render, publication happens on LAST. */
#include "display_control.h"
#include "display_scheduler.h"
#include "display_panel.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include <string.h>

#define DRAW_BUF_SIZE (LCD_H_RES / 8 * 100 + 56)
#define LVGL_TICK_PERIOD_MS 50
#define FRAME_POOL_COUNT (DISPLAY_FRAME_BUFFERS + 1)

static const char *TAG = "display_ctrl";
typedef struct {
    lv_display_t *display;
    TaskHandle_t ui_task, worker;
    SemaphoreHandle_t mutex, started, stopped;
    TimerHandle_t tick;
    uint8_t *pool;
    display_scheduler_t frames;
    display_panel_t panel;
    display_panel_info_t panel_info;
    display_error_t last_error;
    display_phase_t last_phase;
    epd_orientation_t orientation;
    unsigned width, height;
    lv_obj_t *screen;
    bool render_open, render_enabled, gray_view;
    display_quality_t next_quality;
    bool next_sleep_after;
    bool has_focus, has_status;
    epd_refresh_rect_t focus, status;
    display_state_t requested_power, applied_power;
    bool power_dirty, stop;
    uint8_t draw_buffer[DRAW_BUF_SIZE] __attribute__((aligned(4)));
} display_ctx_t;

static display_ctx_t s;
static atomic_bool s_trace;
static atomic_uint_least32_t s_refreshes;

static void lock(void) { xSemaphoreTake(s.mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s.mutex); }
static void notify(void) { if (s.worker) xTaskNotifyGive(s.worker); }
static bool on_ui(void)
{
    if (!s.display) return false;
    if (xTaskGetCurrentTaskHandle() == s.ui_task) return true;
    ESP_LOGE(TAG, "UI display API called from non-UI task");
    return false;
}

/* Hints are copied into each committed frame. No LVGL object or mutable
 * refresh mode crosses into the hardware task. */
static unsigned frame_hints(epd_refresh_rect_t hints[DISPLAY_MAX_HINTS])
{
    unsigned count = 0;
    if (s.has_status && display_map_area(s.orientation, &s.status, &hints[count])) ++count;
    if (s.has_focus && display_map_area(s.orientation, &s.focus, &hints[count])) ++count;
    return count;
}

static void worker_task(void *arg)
{
    (void)arg;
    display_panel_open(&s.panel, s.pool + DISPLAY_FRAME_BUFFERS * DISPLAY_PLANE_BYTES);
    if (!s.panel.configured) ESP_LOGE(TAG, "Panel open failed: %s", display_error_name(s.panel.error));
    (void)display_panel_get_info(&s.panel, &s.panel_info);
    xSemaphoreGive(s.started); /* Shared I2C/power must exist before touch init. */
    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (1) {
            lock();
            if (s.stop) { unlock(); xSemaphoreGive(s.stopped); vTaskDelete(NULL); return; }
            if (s.power_dirty) {
                display_state_t power = s.requested_power;
                s.power_dirty = false;
                unlock();
                bool ok = true;
                if (power != DISPLAY_STATE_AWAKE) ok = display_panel_sleep(&s.panel);
                else display_panel_forget(&s.panel);
                lock();
                s.applied_power = power;
                s.power_dirty = s.requested_power != power;
                if (power == DISPLAY_STATE_AWAKE) display_scheduler_retry(&s.frames);
                else s.frames.presented_valid = false;
                unlock();
                if (!ok) ESP_LOGE(TAG, "Display sleep transaction failed");
                continue;
            }
            if (s.applied_power != DISPLAY_STATE_AWAKE || !display_scheduler_take(&s.frames)) {
                unlock(); break;
            }
            display_frame_info_t info = s.frames.active_info;
            unlock();

            display_plan_t plan;
            /* Worker owns active/presented until finish; UI only publishes
             * desired and continues rendering during panel BUSY. */
            display_scheduler_plan(&s.frames, s.panel_info.windows_enabled, &plan);
            bool trace = atomic_load(&s_trace);
            int64_t started = esp_timer_get_time();
            uint32_t before = s.panel.activations;
            if (trace && plan.kind != DISPLAY_PLAN_NONE)
                ESP_LOGI(TAG, "frame=%lu scene=%lu plan=%d windows=%u sleep_after=%d begin",
                         (unsigned long)info.sequence, (unsigned long)info.scene, plan.kind, plan.count, plan.sleep_after);
            display_start_t result = display_panel_start(&s.panel, &plan, s.frames.active[0], s.frames.active[1]);
            /* Never infer commit from a BUSY pin. A deferred backend must run
             * its finish path, including all remaining windows and RAM sync. */
            bool ok = result == DISPLAY_START_COMPLETE ||
                      (result == DISPLAY_START_PENDING && display_panel_finish(&s.panel));
            bool retryable = !ok && display_error_retryable(s.panel.error);
            if (ok && plan.sleep_after && s.panel.state == DISPLAY_PANEL_SLEEPING)
                ESP_LOGI(TAG, "frame=%lu committed; panel deep sleep entered",
                         (unsigned long)info.sequence);
            atomic_fetch_add(&s_refreshes, s.panel.activations - before);
            lock();
            if (plan.kind == DISPLAY_PLAN_NONE) ++s.frames.skipped;
            s.last_error = s.panel.error;
            s.last_phase = s.panel.phase;
            if (!ok && !retryable) display_scheduler_reject(&s.frames);
            else display_scheduler_finish(&s.frames, ok);
            bool faulted = s.frames.faulted;
            unsigned failures = s.frames.failures;
            unlock();
            if (!ok) ESP_LOGE(TAG, "frame=%lu failed error=%s phase=%d; failures=%u state=%s",
                             (unsigned long)info.sequence, display_error_name(s.panel.error), s.panel.phase, failures,
                             faulted ? "FAULT (automatic retry stopped)" : retryable ? "RECOVERING" : "REJECTED");
            if (trace && plan.kind != DISPLAY_PLAN_NONE)
                ESP_LOGI(TAG, "frame=%lu done=%d updates=%lu elapsed=%lldms effective_plan=%d panel_state=%d",
                         (unsigned long)info.sequence, ok,
                         (unsigned long)(s.panel.activations - before),
                         (long long)((esp_timer_get_time() - started) / 1000),
                         s.panel.transaction.kind, s.panel.state);
        }
    }
}

static void tick_cb(TimerHandle_t timer) { (void)timer; lv_tick_inc(LVGL_TICK_PERIOD_MS); }
static void rounder_cb(lv_event_t *event)
{
    lv_area_t *area = lv_event_get_param(event);
    area->x1 &= ~7; area->y1 &= ~7;
    area->x2 |= 7; area->y2 |= 7;
}

static void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    bool last = lv_display_flush_is_last(display);
    if (!s.render_enabled || s.gray_view) { lv_display_flush_ready(display); return; }
    lv_obj_t *screen = lv_screen_active();
    lock();
    if (!s.render_open) {
        if (screen != s.screen) {
            display_scheduler_new_scene(&s.frames);
            s.screen = screen;
        }
        s.render_open = true;
    }
    epd_refresh_rect_t rectangle = {area->x1, area->y1, area->x2, area->y2};
    /* I1 px_map starts with the two-entry (8-byte) palette. */
    display_frame_write_i1(s.frames.render, s.orientation, &rectangle, pixels + 8,
                           (size_t)(area->x2 - area->x1 + 8) / 8);
    if (last) {
        epd_refresh_rect_t hints[DISPLAY_MAX_HINTS];
        unsigned count = frame_hints(hints);
        display_scheduler_submit_with_sleep(&s.frames, DISPLAY_MONO, s.next_quality,
                                             hints, count, s.next_sleep_after);
        s.next_quality = DISPLAY_AUTO;
        s.next_sleep_after = false;
        s.render_open = false;
    }
    unlock();
    /* The chunk can be reused immediately. Only LAST publishes a frame. */
    lv_display_flush_ready(display);
    if (last) notify();
}

void display_control_init(void)
{
    if (s.display) return;
    s.ui_task = xTaskGetCurrentTaskHandle();
    s.width = LCD_H_RES; s.height = LCD_V_RES;
    s.render_enabled = true;
    s.requested_power = s.applied_power = DISPLAY_STATE_AWAKE;
    s.pool = heap_caps_aligned_alloc(64, FRAME_POOL_COUNT * DISPLAY_PLANE_BYTES,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s.mutex = xSemaphoreCreateMutex();
    s.started = xSemaphoreCreateBinary();
    s.stopped = xSemaphoreCreateBinary();
    if (!s.pool || !s.mutex || !s.started || !s.stopped) goto failed;
    uint8_t *buffers[DISPLAY_FRAME_BUFFERS];
    for (unsigned i = 0; i < DISPLAY_FRAME_BUFFERS; ++i) buffers[i] = s.pool + i * DISPLAY_PLANE_BYTES;
    display_scheduler_init(&s.frames, buffers);
    s.display = lv_display_create(s.width, s.height);
    if (!s.display) goto failed;
    lv_display_set_color_format(s.display, LV_COLOR_FORMAT_I1);
    lv_display_set_flush_cb(s.display, flush_cb);
    lv_display_add_event_cb(s.display, rounder_cb, LV_EVENT_INVALIDATE_AREA, NULL);
    lv_display_set_buffers(s.display, s.draw_buffer, NULL, sizeof(s.draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_default(s.display);
    if (xTaskCreate(worker_task, "epd_flush", 6144, NULL, 5, &s.worker) != pdPASS) goto failed;
    xSemaphoreTake(s.started, portMAX_DELAY);
    if (!s.panel.configured) goto failed;
    s.tick = xTimerCreate("lvgl_tick", pdMS_TO_TICKS(LVGL_TICK_PERIOD_MS), pdTRUE, NULL, tick_cb);
    if (!s.tick || xTimerStart(s.tick, 0) != pdPASS) goto failed;
    ESP_LOGI(TAG, "Display ready: %s / %s, %u bytes PSRAM; windows=%d qualified=%d",
             s.panel_info.profile_name, s.panel_info.capabilities.driver_name,
             FRAME_POOL_COUNT * DISPLAY_PLANE_BYTES, s.panel_info.windows_enabled, s.panel_info.windows_qualified);
    return;
failed:
    ESP_LOGE(TAG, "Display initialization failed");
    display_control_deinit();
}

void display_control_deinit(void)
{
    if (s.worker) {
        lock(); s.stop = true; unlock(); notify();
        /* Join instead of deleting a task during an SPI transaction. */
        xSemaphoreTake(s.stopped, portMAX_DELAY);
        s.worker = NULL;
    }
    if (s.tick) { xTimerStop(s.tick, portMAX_DELAY); xTimerDelete(s.tick, portMAX_DELAY); }
    if (s.display) lv_display_delete(s.display);
    if (s.started) vSemaphoreDelete(s.started);
    if (s.stopped) vSemaphoreDelete(s.stopped);
    if (s.mutex) vSemaphoreDelete(s.mutex);
    heap_caps_free(s.pool);
    memset(&s, 0, sizeof(s));
}

void epd_display_scene_changed(void)
{
    if (!on_ui()) return;
    lock();
    display_scheduler_new_scene(&s.frames);
    s.render_open = false;
    s.screen = lv_screen_active();
    s.has_focus = false;
    s.gray_view = false;
    s.next_sleep_after = false;
    unlock();
    lv_obj_invalidate(lv_screen_active());
}

void epd_display_request_clean(void)
{
    if (!on_ui()) return;
    lock();
    s.next_quality = DISPLAY_CLEAN;
    /* Only an explicit user retry can re-arm a latched fault. */
    if (s.frames.faulted) display_scheduler_retry(&s.frames);
    unlock();
    lv_obj_invalidate(lv_screen_active());
}

void epd_display_request_fast_sleep(void)
{
    if (!on_ui()) return;
    lock();
    if (s.next_quality != DISPLAY_CLEAN)
        s.next_quality = s.panel_info.capabilities.fast_full ? DISPLAY_FAST : DISPLAY_CLEAN;
    s.next_sleep_after = true;
    if (s.frames.faulted) display_scheduler_retry(&s.frames);
    unlock();
    lv_obj_invalidate(lv_screen_active());
}

void epd_display_hint_region(const lv_area_t *area)
{
    if (!on_ui()) return;
    s.has_focus = area != NULL;
    if (area) s.focus = (epd_refresh_rect_t){area->x1, area->y1, area->x2, area->y2};
}
void epd_display_set_status_area(const lv_area_t *area)
{
    if (!on_ui()) return;
    s.has_status = area != NULL;
    if (area) s.status = (epd_refresh_rect_t){area->x1, area->y1, area->x2, area->y2};
}
void epd_display_set_orientation(epd_orientation_t orientation)
{
    if (!on_ui() || orientation > EPD_ORIENT_LANDSCAPE_INVERTED || orientation == s.orientation) return;
    s.orientation = orientation;
    s.width = orientation & 1 ? LCD_V_RES : LCD_H_RES;
    s.height = orientation & 1 ? LCD_H_RES : LCD_V_RES;
    epd_display_scene_changed();
    s.next_quality = DISPLAY_CLEAN;
    s.has_status = false;
    lv_display_set_resolution(s.display, s.width, s.height);
}

epd_orientation_t epd_display_get_orientation(void) { return s.orientation; }
uint16_t epd_display_control_get_horizontal_resolution(void) { return s.width; }
uint16_t epd_display_control_get_vertical_resolution(void) { return s.height; }
uint32_t epd_display_get_refresh_count(void) { return atomic_load(&s_refreshes); }
void epd_display_set_refresh_trace(bool enabled) { atomic_store(&s_trace, enabled); }
bool epd_display_is_idle(void)
{
    if (!s.mutex) return false;
    lock();
    bool idle = !s.frames.pending && !s.frames.in_flight && !s.power_dirty &&
                !s.render_open && !s.frames.faulted;
    unlock();
    return idle;
}

bool epd_display_get_stats(epd_display_stats_t *stats)
{
    if (!s.mutex || !stats) return false;
    lock();
    *stats = (epd_display_stats_t) {
        .submitted = s.frames.sequence, .presented = s.frames.presented_info.sequence,
        .coalesced = s.frames.coalesced, .skipped = s.frames.skipped,
        .rejected = s.frames.rejected,
        .physical_updates = atomic_load(&s_refreshes), .scene = s.frames.scene,
        .pending = s.frames.pending, .in_flight = s.frames.in_flight,
        .faulted = s.frames.faulted, .consecutive_failures = s.frames.failures,
        .last_error = s.last_error, .last_phase = s.last_phase,
    };
    unlock();
    return true;
}

bool epd_display_get_panel_info(display_panel_info_t *info)
{
    if (!s.display || !info) return false;
    *info = s.panel_info;
    return true;
}

/* Compatibility APIs: requests/hints only, never persistent hardware modes. */
void epd_display_set_flush_mode(epd_flush_mode_t mode)
{
    if (mode == EPD_FLUSH_MODE_FULL) epd_display_request_clean();
    else if (on_ui() && mode == EPD_FLUSH_MODE_FAST)
        s.next_quality = s.panel_info.capabilities.fast_full ? DISPLAY_FAST : DISPLAY_CLEAN;
}
void epd_display_set_flush_mode_next_frame(epd_flush_mode_t mode) { epd_display_set_flush_mode(mode); }
void epd_display_set_flush_mode_next_frame_with_base(epd_flush_mode_t mode, bool clean)
{
    if (clean) epd_display_request_clean();
    else epd_display_set_flush_mode(mode);
}
epd_flush_mode_t epd_display_get_flush_mode(void) { return EPD_FLUSH_MODE_PARTIAL_ALL; }
void epd_display_set_refresh_area(bool enable, const lv_area_t *area) { epd_display_hint_region(enable ? area : NULL); }
void epd_display_set_overlay_area(const lv_area_t *area) { epd_display_set_status_area(area); }
void epd_display_clear_buffer(void)
{
    if (!on_ui()) return;
    lock(); memset(s.frames.render, 0xff, DISPLAY_PLANE_BYTES); unlock();
}
void epd_display_flush_once(epd_flush_mode_t mode)
{
    if (!on_ui()) return;
    epd_display_set_flush_mode(mode);
    lv_obj_invalidate(lv_screen_active());
}
void epd_display_sync_base(void) { /* Baseline belongs to the panel transaction. */ }

int epd_display_control_sleep_ctrl(bool on)
{
    if (!s.mutex) return -1;
    lock();
    s.requested_power = on ? DISPLAY_STATE_AWAKE : DISPLAY_STATE_SLEEPING;
    s.power_dirty = true;
    unlock(); notify(); return 0;
}
int epd_display_control_pwr_ctrl(bool on)
{
    /* The legacy API did not switch a physical rail. OFF suspends transactions;
     * wake always rebuilds the display. Actual rail control stays board-specific. */
    if (!s.mutex) return -1;
    lock();
    s.requested_power = on ? DISPLAY_STATE_AWAKE : DISPLAY_STATE_POWERED_OFF;
    s.power_dirty = true;
    unlock(); notify(); return 0;
}
int epd_display_control_set_render_enabled(bool enabled)
{
    if (!on_ui()) return -1;
    s.render_enabled = enabled;
    if (enabled) lv_obj_invalidate(lv_screen_active());
    return 0;
}
static bool gray_supported(void)
{
    if (s.panel_info.capabilities.absolute_gray) return true;
    ESP_LOGE(TAG, "Panel does not support absolute grayscale");
    return false;
}
void epd_display_enter_4gray_mode(void) { if (on_ui() && gray_supported()) s.gray_view = true; }
void epd_display_exit_4gray_mode(void)
{
    if (!on_ui()) return;
    s.gray_view = false;
    epd_display_scene_changed();
    epd_display_request_clean();
}
void epd_display_show_4gray_buffers(const uint8_t *plane0, const uint8_t *plane1)
{
    if (!on_ui() || !plane0 || !plane1 || !gray_supported()) return;
    s.gray_view = true;
    lock();
    memcpy(s.frames.desired[0], plane0, DISPLAY_PLANE_BYTES);
    memcpy(s.frames.desired[1], plane1, DISPLAY_PLANE_BYTES);
    display_scheduler_submit(&s.frames, DISPLAY_GRAY, DISPLAY_AUTO, NULL, 0);
    unlock(); notify();
}
void epd_display_show_4gray_image(const uint8_t *image)
{
    if (!on_ui() || !image || !gray_supported()) return;
    s.gray_view = true;
    lock();
    memset(s.frames.desired[0], 0, DISPLAY_PLANE_BYTES);
    memset(s.frames.desired[1], 0, DISPLAY_PLANE_BYTES);
    for (unsigned y = 0; y < DISPLAY_PANEL_HEIGHT; ++y) {
        for (unsigned x = 0; x < DISPLAY_PANEL_WIDTH; ++x) {
            unsigned pixel = (image[y * (DISPLAY_PANEL_WIDTH / 4) + x / 4] >> (6 - (x % 4) * 2)) & 3;
            size_t offset = x * DISPLAY_PANEL_STRIDE + y / 8;
            uint8_t mask = (uint8_t)(1U << (7 - (y % 8)));
            if (pixel & 1) s.frames.desired[0][offset] |= mask;
            if (pixel & 2) s.frames.desired[1][offset] |= mask;
        }
    }
    display_scheduler_submit(&s.frames, DISPLAY_GRAY, DISPLAY_AUTO, NULL, 0);
    unlock(); notify();
}
