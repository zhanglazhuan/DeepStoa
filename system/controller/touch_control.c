// system/controller/touch_control.c
// Touch controller — LVGL input device wrapper for FT6336
// Ported from D:\Codes\EPOS\epos\drivers\epd_touch_control.c

#include "esp_log.h"
#include <lvgl.h>
#include "touch_control.h"
#include "display_control.h"
#include "ft6336.h"
#include "aw9523.h"
#include "deepstoa_v1.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "touch_ctrl";

lv_indev_t *touch_indev = NULL;
lv_group_t *input_group = NULL;
typedef struct {
    touch_observer_t observer, interceptor;
    bool modal, suspended, hibernating;
    int32_t x, y;
    bool pressed;
} touch_ctx_t;

static touch_ctx_t s_touch_ctx;
void touch_control_set_modal(bool modal) { s_touch_ctx.modal = modal; }
bool touch_control_is_modal(void) { return s_touch_ctx.modal; }
void touch_control_set_interceptor(touch_observer_t interceptor) { s_touch_ctx.interceptor = interceptor; }

void touch_control_set_observer(touch_observer_t observer)
{
    s_touch_ctx.observer = observer;
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    if (s_touch_ctx.suspended) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    static ft6336_touch_data_t td;
    if (ft6336_read(&td) == ESP_OK && td.count > 0) {
        s_touch_ctx.x = td.points[0].x;
        s_touch_ctx.y = td.points[0].y;
        s_touch_ctx.pressed = (td.points[0].event != FT6336_EVENT_UP);
    } else {
        s_touch_ctx.pressed = false;
    }

    // Orientation mapping
    int16_t lx = s_touch_ctx.x, ly = s_touch_ctx.y;
    switch (epd_display_get_orientation()) {
    case EPD_ORIENT_LANDSCAPE:
        lx = s_touch_ctx.y; ly = LCD_H_RES - 1 - s_touch_ctx.x; break;
    case EPD_ORIENT_PORTRAIT_INVERTED:
        lx = LCD_H_RES - 1 - s_touch_ctx.x; ly = LCD_V_RES - 1 - s_touch_ctx.y; break;
    case EPD_ORIENT_LANDSCAPE_INVERTED:
        lx = LCD_V_RES - 1 - s_touch_ctx.y; ly = s_touch_ctx.x; break;
    default: break;
    }

    if (lx < 0) lx = 0;
    if (ly < 0) ly = 0;
    int16_t mx = epd_display_control_get_horizontal_resolution() - 1;
    int16_t my = epd_display_control_get_vertical_resolution() - 1;
    if (lx > mx) lx = mx;
    if (ly > my) ly = my;

    data->point.x = lx;
    data->point.y = ly;
    data->state = s_touch_ctx.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    if (!s_touch_ctx.modal && ((s_touch_ctx.interceptor && s_touch_ctx.interceptor(&data->point, s_touch_ctx.pressed)) ||
        (s_touch_ctx.observer && s_touch_ctx.observer(&data->point, s_touch_ctx.pressed)))) {
        lv_indev_wait_release(indev);
    }
}

void touch_control_init(void)
{
    touch_indev = lv_indev_create();
    if (touch_indev) {
        lv_indev_set_type(touch_indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(touch_indev, touch_read_cb);
        ESP_LOGI(TAG, "Touch input initialized");
    }

    input_group = lv_group_create();
    lv_group_set_default(input_group);
    lv_indev_set_group(touch_indev, input_group);
}

esp_err_t touch_control_set_power(bool on)
{
    if (!touch_indev) return ESP_ERR_INVALID_STATE;
    if (!on) {
        if (s_touch_ctx.suspended && s_touch_ctx.hibernating) return ESP_OK;
        s_touch_ctx.suspended = true;
        s_touch_ctx.pressed = false;
        lv_indev_enable(touch_indev, false);
        lv_indev_reset(touch_indev, NULL);
        lv_timer_pause(lv_indev_get_read_timer(touch_indev));
        esp_err_t err = ft6336_sleep(true);
        s_touch_ctx.hibernating = err == ESP_OK;
        if (err != ESP_OK) ESP_LOGW(TAG, "Touch sleep failed; input remains disabled: %s", esp_err_to_name(err));
        return err;
    }
    if (!s_touch_ctx.suspended) return ESP_OK;
    if (!aw9523_get_i2c_bus()) return ESP_ERR_INVALID_STATE;
    /* Hibernation cannot be undone by assuming the I2C port is still awake. */
    aw9523_set_pin(DEEPV1_AW_PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    aw9523_set_pin(DEEPV1_AW_PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(350));
    s_touch_ctx.hibernating = false;
    esp_err_t err = ft6336_sleep(false);
    if (err != ESP_OK) { ESP_LOGE(TAG, "Touch wake failed: %s", esp_err_to_name(err)); return err; }
    s_touch_ctx.suspended = false;
    lv_indev_reset(touch_indev, NULL);
    lv_indev_wait_release(touch_indev);
    lv_timer_resume(lv_indev_get_read_timer(touch_indev));
    lv_indev_enable(touch_indev, true);
    return ESP_OK;
}
