/* Low-battery policy and shutdown coordinator. Runs only on the LVGL thread.
 * V1.1 cannot disconnect the cell: shutdown means MCU + panel deep sleep.
 * GPIO8 combines the power key and USB insertion (schematic pages 1,2,4). */
#include "power.h"
#include "power_policy.h"
#include "battery.h"
#include "app_event.h"
#include "flash_control.h"
#include "display_control.h"
#include "touch_control.h"
#include "app_manager.h"
#include "audio_service.h"
#include "audio_capture.h"
#include "log_system.h"
#include "sd_access_guard.h"
#include "fs_control.h"
#include "usb_storage.h"
#include "aw9523.h"
#include "lv_bottom_sheet.h"
#include "lv_ui_style_guide.h"
#include "lv_theme_hardcore.h"
#include "deepstoa_v1.h"
#include "deepstoa_wake.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_system.h"

#define LOCK_KEY "battery_lock"
#define DISPLAY_TIMEOUT_US (20LL * 1000000)
#define SHUTDOWN_POLL_MS 100
#define WARNING_RETRY_MS 1000
static const char *TAG = "power";
typedef struct {
    power_policy_t policy;
    bool ready, runtime, prepared;
    lv_timer_t *action_timer;
    lv_bottom_sheet_t *sheet;
    lv_obj_t *lock;
    int64_t frame_started;
    uint32_t frame_sequence;
} power_ctx_t;

static power_ctx_t s_power_ctx;

static void action_timer_cb(lv_timer_t *timer);

/* Normal operation leaves this timer paused. A deadline uses one callback;
 * only terminal hardware drain uses the short polling period. */
static void schedule_action(uint32_t delay_ms)
{
    lv_timer_set_period(s_power_ctx.action_timer, delay_ms ? delay_ms : 1);
    lv_timer_reset(s_power_ctx.action_timer);
    lv_timer_resume(s_power_ctx.action_timer);
    if (!delay_ms) lv_timer_ready(s_power_ctx.action_timer);
}

static void save_lock(void)
{
    fdb_err_t err = fdb_kv_set(&g_kvdb, LOCK_KEY, s_power_ctx.policy.locked ? "1" : "0");
    if (err != FDB_NO_ERR) ESP_LOGE(TAG, "Cannot persist battery lock: %d", err);
}

static void close_sheet(void)
{
    if (s_power_ctx.sheet) { lv_obj_delete(s_power_ctx.sheet->overlay); s_power_ctx.sheet = NULL; }
}

static void acknowledge(lv_event_t *event)
{
    (void)event;
    power_policy_acknowledge(&s_power_ctx.policy);
    lv_timer_pause(s_power_ctx.action_timer);
    close_sheet();
    touch_control_set_modal(false);
    lv_display_trigger_activity(NULL);
}

static void shutdown_clicked(lv_event_t *event)
{
    (void)event;
    /* Defer teardown until the button callback has returned. */
    schedule_action(0);
}

static void show_sheet(bool critical)
{
    close_sheet();
    touch_control_set_modal(true);
    s_power_ctx.sheet = lv_bottom_sheet_create(lv_layer_sys());
    if (!s_power_ctx.sheet) {
        ESP_LOGE(TAG, "Cannot allocate battery warning");
        schedule_action(critical ? 0 : WARNING_RETRY_MS);
        if (!critical) touch_control_set_modal(false);
        return;
    }
    lv_bottom_sheet_set_dismissible(s_power_ctx.sheet, false);
    lv_bottom_sheet_add_header(s_power_ctx.sheet, critical ? "Battery critically low" : "Low battery");
    lv_obj_t *content = lv_bottom_sheet_get_content(s_power_ctx.sheet);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, 24, 0);
    lv_obj_t *text = lv_label_create(content);
    lv_obj_set_width(text, LV_PCT(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
    if (critical) lv_label_set_text(text,
        "Battery is 5% or lower. Charge before using the device again.\n"
        "Shutting down automatically in 30 seconds.");
    else lv_label_set_text(text, "Battery is 10% or lower. Please charge soon.");
    lv_obj_t *button = lv_button_create(content);
    ui_style_set_btn_primary(button);
    lv_obj_set_width(button, LV_PCT(100));
    ui_style_set_btn_size_large(button);
    lv_obj_add_event_cb(button, critical ? shutdown_clicked : acknowledge, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, critical ? "Shut down" : "OK");
    lv_obj_center(label);
    epd_display_request_clean();
}

static void prepare_shutdown(void)
{
    if (s_power_ctx.prepared) return;
    s_power_ctx.prepared = true;
    if (s_power_ctx.runtime) {
        /* stop_func saves the active app; audio saves before stopping its engine. */
        app_manager_delete();
        audio_service_checkpoint();
        audio_service_deinit();
        log_system_shutdown();
        sd_access_guard_block(true);
    }
    close_sheet();
    touch_control_set_modal(true);
    epd_display_scene_changed();
    s_power_ctx.lock = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_power_ctx.lock);
    lv_obj_set_size(s_power_ctx.lock, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_power_ctx.lock, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_power_ctx.lock, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_power_ctx.lock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *label = lv_label_create(s_power_ctx.lock);
    /* Fits on one line in portrait as well as landscape. No clock or buttons. */
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_black(), 0);
    lv_label_set_text(label, "Low battery. Please charge before use.");
    lv_obj_center(label);
    epd_display_stats_t stats = {0};
    epd_display_get_stats(&stats);
    s_power_ctx.frame_sequence = stats.submitted;
    s_power_ctx.frame_started = esp_timer_get_time();
    epd_display_request_clean();
    epd_display_request_fast_sleep(); /* CLEAN wins; sleep after the frame commits. */
    if (touch_indev) lv_indev_enable(touch_indev, false);
    /* Publish the final frame before stopping ordinary LVGL timers. */
    lv_refr_now(NULL);
    lv_timer_t *timer = NULL;
    while ((timer = lv_timer_get_next(timer)) != NULL) {
        if (timer != s_power_ctx.action_timer) lv_timer_pause(timer);
    }
    schedule_action(SHUTDOWN_POLL_MS);
}

static void sleep_now(void)
{
    /* Production uses the key's second GPIO8 contact, shared with USB wake.
     * Development additionally uses active-low BOOT via EXT0; EXT1 remains
     * available for USB insertion. Never arm a source already held active. */
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_err_t wake_err = ESP_OK;
    bool wake_high = gpio_get_level(DEEPV1_PIN_WAKEUP_MCU) != 0;
    if (!wake_high)
        wake_err = esp_sleep_enable_ext1_wakeup_io(1ULL << DEEPV1_PIN_WAKEUP_MCU, ESP_EXT1_WAKEUP_ANY_HIGH);
    bool need_timer = wake_high || wake_err != ESP_OK;
#if CONFIG_DEEPSTOA_WAKE_USE_BOOT
    bool boot_pressed = gpio_get_level(DEEPV1_PIN_BOOT) == 0;
    esp_err_t boot_err = boot_pressed ? ESP_ERR_INVALID_STATE : esp_sleep_enable_ext0_wakeup(DEEPV1_PIN_BOOT, 0);
    need_timer |= boot_err != ESP_OK;
#endif
    if (need_timer)
        ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(POWER_CHARGE_POLL_US));
    if (wake_err != ESP_OK) ESP_LOGE(TAG, "Key/USB wake unavailable: %s", esp_err_to_name(wake_err));
    /* The display worker has completed its final transaction before rail changes. */
    if (touch_indev) lv_indev_enable(touch_indev, false);
    touch_control_set_power(false);
    aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 0);
    aw9523_set_pin(DEEPV1_AW_PIN_EN_MOTOR, 0);
    aw9523_set_pin(DEEPV1_AW_PIN_LCD_POWER, 0);
    gpio_set_level(DEEPV1_PIN_EN_POWER, 0);
    gpio_hold_en(DEEPV1_PIN_EN_POWER);
    gpio_deep_sleep_hold_en();
    ESP_LOGI(TAG, "Low battery shutdown (MCU deep sleep)");
    esp_deep_sleep_start();
}

void power_prepare_boot(void)
{
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis(DEEPV1_PIN_EN_POWER);
}

/* battery emits synchronously on the LVGL thread. The payload contains cable
 * validity as well as charge state, so even USB-only changes drive recovery. */
static void on_battery_event(app_event_t event, const void *data)
{
    if (event != APP_EVENT_BATTERY_CHANGED || !data || !s_power_ctx.ready || s_power_ctx.prepared) return;
    const app_event_battery_t *battery = data;
    bool was_locked = s_power_ctx.policy.locked;
    power_policy_update(&s_power_ctx.policy, battery->percent, battery->usb_known && battery->usb_connected);
    if (s_power_ctx.policy.locked != was_locked) {
        save_lock();
        if (s_power_ctx.policy.locked) {
            schedule_action((uint32_t)(POWER_SHUTDOWN_DELAY_US / 1000));
            show_sheet(true);
        } else {
            lv_timer_pause(s_power_ctx.action_timer);
            close_sheet();
            touch_control_set_modal(false);
        }
    }
    if (s_power_ctx.policy.warning && !s_power_ctx.sheet && s_power_ctx.runtime) show_sheet(false);
}

esp_err_t power_init(void)
{
    if (s_power_ctx.ready) return ESP_OK;
    rtc_gpio_deinit(DEEPV1_PIN_WAKEUP_MCU);
    gpio_config_t wake = {.pin_bit_mask = 1ULL << DEEPV1_PIN_WAKEUP_MCU,
        .mode = GPIO_MODE_INPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE};
    esp_err_t err = gpio_config(&wake);
    if (err != ESP_OK) return err;
#if CONFIG_DEEPSTOA_WAKE_USE_BOOT
    rtc_gpio_deinit(DEEPV1_PIN_BOOT);
    gpio_config_t boot = {.pin_bit_mask = 1ULL << DEEPV1_PIN_BOOT,
        .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    err = gpio_config(&boot);
    if (err != ESP_OK) return err;
#endif
    s_power_ctx.action_timer = lv_timer_create(action_timer_cb, SHUTDOWN_POLL_MS, NULL);
    if (!s_power_ctx.action_timer) return ESP_ERR_NO_MEM;
    lv_timer_pause(s_power_ctx.action_timer);
    const char *saved = fdb_kv_get(&g_kvdb, LOCK_KEY);
    bool saved_lock = saved && saved[0] == '1';
    s_power_ctx.policy.locked = saved_lock;
    power_policy_update(&s_power_ctx.policy, battery_get_percent(), battery_usb_is_connected());
    if (saved_lock != s_power_ctx.policy.locked) save_lock();
    s_power_ctx.ready = true;
    app_event_register(on_battery_event);
    /* Check the cached startup sample once: battery's initial event preceded
     * our subscription. A blocked boot publishes only the single-line screen. */
    if (s_power_ctx.policy.locked) prepare_shutdown();
    return ESP_OK;
}

bool power_boot_allowed(void) { return s_power_ctx.ready && !s_power_ctx.policy.locked; }
void power_mark_system_ready(void)
{
    s_power_ctx.runtime = true;
    if (s_power_ctx.policy.warning && !s_power_ctx.sheet) show_sheet(false);
}
bool power_is_shutting_down(void) { return s_power_ctx.prepared; }

static void action_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_power_ctx.prepared) {
        lv_timer_pause(s_power_ctx.action_timer);
        if (s_power_ctx.policy.locked) prepare_shutdown();
        else if (s_power_ctx.policy.warning && !s_power_ctx.sheet && s_power_ctx.runtime) show_sheet(false);
        return;
    }

    /* Wait for the actual lock frame, not merely LVGL's asynchronous flush.
     * A failed display has a bounded wait so it cannot exhaust the battery. */
    epd_display_stats_t stats = {0};
    bool displayed = epd_display_get_stats(&stats) && stats.submitted > s_power_ctx.frame_sequence &&
        stats.presented == stats.submitted && epd_display_is_idle();
    bool timeout = esp_timer_get_time() - s_power_ctx.frame_started >= DISPLAY_TIMEOUT_US;
    if (!displayed && !timeout) return;
    /* The panel driver bounds its own transactions. Never cut a live SPI/I2C
     * transaction, even when the final frame has exceeded our UI deadline. */
    if (stats.in_flight) return;
    if (timeout && !displayed) ESP_LOGE(TAG, "Lock frame did not commit before shutdown timeout");
    /* Stop USB host access and drain its deferred writes before sleeping. */
    if (s_power_ctx.runtime && !audio_capture_prepare_shutdown()) return;
    if (s_power_ctx.runtime && usb_storage_prepare_shutdown() != ESP_OK) return;
    /* Give existing local writers a bounded drain period. Never unmount a
     * filesystem with live handles; prioritize battery protection on timeout. */
    if (s_power_ctx.runtime && !sd_access_guard_idle() && !timeout) return;
    if (s_power_ctx.runtime && !sd_access_guard_idle()) ESP_LOGW(TAG, "SD handles still open at shutdown deadline");
    if (s_power_ctx.runtime && sd_access_guard_idle()) fs_control_unmount();
    /* Join the display worker before cutting its rail. On a display timeout,
     * a queued retry must not race the last stats snapshot and start SPI here. */
    display_control_deinit();
    sleep_now();
}
