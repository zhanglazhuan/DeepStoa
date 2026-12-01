// main/DeepStoa.c
// DeepStoa entry point — LVGL + launcher + apps

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "lvgl.h"

#include "deepstoa_v1.h"
#include "aw9523.h"
#include "monitor.h"
#include "flash_control.h"
#include "display_control.h"
#include "touch_control.h"
#include "app_manager.h"
#include "fs_control.h"
#include "wifi_manager.h"
#include "wifi_service.h"
#include "audio_service.h"
#include "ota.h"
#include "usb_storage.h"
#include "lockscreen.h"
#include "time_service.h"
#include "alarm_service.h"
#include "launcher.h"
#include "settings_app.h"
#include "clock_app.h"
#include "../apps/chat/app.h"
#include "../apps/todolist/app.h"
#include "anki_app.h"
#include "calendar_app.h"
#include "news_app.h"
#include "player_app.h"
#include "reader_app.h"
#include "../apps/tovo/app.h"
#include "../apps/pomodoro/app.h"
#include "../apps/mistakebook/app.h"
#include "../apps/weather/app.h"
#include "ft6336.h"
#include "lv_status_bar.h"
#include "battery.h"
#include "power.h"
#include "lv_alarm_alert.h"
#include "ui_fonts.h"
#include "lv_theme_hardcore.h"

static const char *TAG = "deepstoa";

void app_main(void)
{
    ESP_LOGI(TAG, "=== DeepStoa Starting ===");
    /* Force the SoC reset-reason implementation into the image.  Without a
     * reference, the weak flash-resident fallback can satisfy the brownout
     * ISR and cause a cache error while flash is disabled. */
    ESP_LOGI(TAG, "Reset reason: %d", (int)esp_reset_reason());

    /* ---- 0. 资源监控 ----
     * 放在最前面：它启动时会立刻打一份基线，那是"什么都还没起来时内部 RAM
     * 有多少"，后面每 60 秒一次的数字都要和它比。同时装上堆分配失败钩子 ——
     * 报告跑在 esp_timer 任务上，main 就算在 LVGL 里活锁了它照样出报告。 */
    monitor_init();

    // ---- 1. Init LVGL ----
    ESP_LOGI(TAG, "Init LVGL...");
    lv_init();

    // ---- 2. Init display (LVGL + e-ink) ----
    power_prepare_boot();
    ESP_LOGI(TAG, "Init display...");
    display_control_init();
    if (!lv_display_get_default()) {
        ESP_LOGE(TAG, "Display unavailable; stopping UI initialization");
        ota_reject_pending_boot();
        return;
    }

    // ---- 3. Init touch ----
    ESP_LOGI(TAG, "Init touch...");
    // The display has initialized AW9523 and enabled the shared LCD_3V3 rail.
    aw9523_set_pin(DEEPV1_AW_PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    aw9523_set_pin(DEEPV1_AW_PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(350));
    esp_err_t ret = ft6336_init_shared(aw9523_get_i2c_bus(), GPIO_NUM_NC,
                                       DEEPV1_TOUCH_I2C_ADDR);
    if (ret == ESP_OK) {
        touch_control_init();
        ESP_LOGI(TAG, "Touch ready");
    } else {
        ESP_LOGW(TAG, "Touch init failed (0x%X)", ret);
    }

    launcher_gesture_init();

    // ---- 3b. Init status bar (global, on lv_layer_top) ----
    ESP_LOGI(TAG, "Init status bar...");
    lv_status_bar_init();
    battery_init();

    /* 闹钟/计时提醒画在 lv_layer_top 上 —— 到点时用户可能在任何 app 里 */
    lv_alarm_alert_init();

    // ---- 3c. Init custom fonts & theme (must be before any UI that uses custom_font_normal) ----
    ESP_LOGI(TAG, "Init fonts & theme...");
    ui_fonts_init();
    lv_theme_hardcore_init(lv_display_get_default(), false, LV_FONT_NORMAL);

    // ---- 4. Init flash storage ----
    ESP_LOGI(TAG, "Init FlashDB...");
    if (!flash_control_init()) {
        ESP_LOGE(TAG, "FlashDB unavailable; check the flashed partition table");
        ota_reject_pending_boot();
        lv_obj_t *storage_error = lv_label_create(lv_screen_active());
        lv_label_set_text(storage_error,
                          "Storage unavailable\nCheck partition table and serial log");
        lv_obj_center(storage_error);
        while (1) {
            lv_timer_handler();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    /* Gate low-battery boots before SD, Wi-Fi, audio or apps start. Only the
     * single-line charge message is rendered, then the MCU returns to sleep. */
    ESP_ERROR_CHECK(power_init());
    while (!power_boot_allowed()) {
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    /* Prepare OTA queues; trial firmware is confirmed only after the launcher
     * is ready and the LVGL loop has continued for 15 seconds. */
    ESP_LOGI(TAG, "Init OTA...");
    ota_init();

    /* Mount app storage before any service reads or writes SD-backed state.
     * In particular, alarms must load their saved state before defaulting. */
    ESP_LOGI(TAG, "Mount SD card...");
    esp_err_t sd_err = fs_control_init();
    if (sd_err != ESP_OK) {
        ESP_LOGW(TAG, "SD unavailable; app state cannot be loaded or saved: %s",
                 esp_err_to_name(sd_err));
    }

    /* ---- 4b. 系统级服务：必须比 app 活得久 ----
     * 时间服务要在任何 app 之前起来 —— 时区和 12/24h 是它持久化的，
     * 状态栏和闹钟服务都依赖它每分钟广播的 APP_EVENT_CLOCK_TICK。 */
    ESP_LOGI(TAG, "Init time service...");
    time_service_init();

    /* 闹钟和计时器同理：退出 Clock app 不该让番茄钟停摆。 */
    ESP_LOGI(TAG, "Init alarm service...");
    alarm_service_init();

    /* Restore the saved radio preference in a system-owned background task. */
    ESP_LOGI(TAG, "Init Wi-Fi manager...");
    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(wifi_service_init());

    /* 播放会话必须比 player app 活得久：退出播放器不该断音。 */
    audio_service_init();
    ESP_ERROR_CHECK(usb_storage_init());

    // ---- 5. Init app manager ----
    ESP_LOGI(TAG, "Init App Manager...");
    ESP_ERROR_CHECK(app_manager_init());

    // ---- 6. Register apps ----
    ESP_LOGI(TAG, "Register apps...");
    settings_init();
    clock_app_init();
    chat_init();
    todolist_init();
    anki_init();
    calendar_init();
    news_app_init();
    player_init();
    reader_init();
    tovo_init();
    mistakebook_init();
    pomodoro_init();
    weather_init();

    // ---- 7. Show launcher home ----
    ESP_LOGI(TAG, "Show launcher home...");
    launcher_home_ui();
    ESP_ERROR_CHECK(lockscreen_init());
    ota_mark_system_ready();
    power_mark_system_ready();

    ESP_LOGI(TAG, "=== DeepStoa Ready ===");

    // ---- 8. LVGL main loop ----
    while (1) {
        lv_timer_handler();
        if (!power_is_shutting_down()) usb_storage_process();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
