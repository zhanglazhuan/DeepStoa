/* V1.1 battery monitor, ported from debug/t_battery.
 * Sampling and event delivery run on the LVGL thread. The display owns
 * GPIO17 and the shared AW9523 bus; never reset it here. */
#include "battery.h"
#include <string.h>
#include "app_event.h"
#include "lvgl.h"
#include "aw9523.h"
#include "deepstoa_v1.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_timer.h"

#define BAT_SAMPLES 32
#define BAT_STATUS_PERIOD_MS 5000
#define BAT_VOLTAGE_PERIOD_US (5LL * 60 * 1000000)

static const char *TAG = "battery";
typedef struct {
    adc_oneshot_unit_handle_t adc;
    adc_cali_handle_t cali;
    adc_channel_t channel;
    lv_timer_t *timer;
    int64_t next_voltage_us;
    int last_percent;
    bool last_charging;
    bool charging_known;
    bool usb_connected;
    bool usb_known;
    bool initialized;
    battery_backend_t backend;
    bool backend_set;
} battery_ctx_t;

static battery_ctx_t s_battery_ctx = {.last_percent = -1};

static int battery_percent_from_mv(int mv)
{
    static const struct { int mv, pct; } curve[] = {
        {4200, 100}, {4000, 85}, {3900, 75}, {3800, 60},
        {3700, 40}, {3600, 20}, {3500, 10}, {3300, 0},
    };
    if (mv >= curve[0].mv) return 100;
    for (unsigned i = 1; i < sizeof(curve) / sizeof(curve[0]); ++i) {
        if (mv >= curve[i].mv)
            return curve[i].pct + (mv - curve[i].mv) *
                (curve[i - 1].pct - curve[i].pct) / (curve[i - 1].mv - curve[i].mv);
    }
    return 0;
}

static bool read_voltage(int *out_mv)
{
    if (s_battery_ctx.backend_set)
        return s_battery_ctx.backend.read_voltage_mv(out_mv, s_battery_ctx.backend.user_data);
    if (!s_battery_ctx.adc || !s_battery_ctx.cali) return false;
    int sum = 0, count = 0;
    for (int i = 0; i < BAT_SAMPLES; ++i) {
        int raw, mv;
        if (adc_oneshot_read(s_battery_ctx.adc, s_battery_ctx.channel, &raw) != ESP_OK) continue;
        if (adc_cali_raw_to_voltage(s_battery_ctx.cali, raw, &mv) != ESP_OK) continue;
        sum += mv;
        ++count;
    }
    // C4 filters the divider; no sleeps inside the UI callback.
    if (count < BAT_SAMPLES / 2) return false;
    *out_mv = (sum * 2 + count / 2) / count;
    return true;
}

static bool read_charging(bool *out_charging)
{
    if (s_battery_ctx.backend_set)
        return s_battery_ctx.backend.read_charging(out_charging, s_battery_ctx.backend.user_data);
    uint8_t port;
    s_battery_ctx.usb_known = false;
    if (!aw9523_get_i2c_bus() || aw9523_read_port_checked(1, &port) != ESP_OK) return false;
    bool usb = !(port & (1U << AW9523_GET_BIT(DEEPV1_AW_PIN_USB_DETECT)));
    s_battery_ctx.usb_known = true;
    s_battery_ctx.usb_connected = usb;
    bool chag = !(port & (1U << AW9523_GET_BIT(DEEPV1_AW_PIN_CHARGE)));
    *out_charging = usb && chag;
    return true;
}

static void battery_sample(void)
{
    int old_percent = s_battery_ctx.last_percent;
    bool old_charging = s_battery_ctx.last_charging;
    bool old_known = s_battery_ctx.charging_known;
    bool old_usb = s_battery_ctx.usb_connected;
    bool old_usb_known = s_battery_ctx.usb_known;
    int64_t now = esp_timer_get_time();
    if (now >= s_battery_ctx.next_voltage_us) {
        int mv;
        if (read_voltage(&mv) && mv >= 2500 && mv <= 4350) {
            s_battery_ctx.last_percent = battery_percent_from_mv(mv);
            s_battery_ctx.next_voltage_us = now + BAT_VOLTAGE_PERIOD_US;
            ESP_LOGI(TAG, "VBAT=%d mV estimated_level=%d%%", mv, s_battery_ctx.last_percent);
        } else {
            // Retry at the next 5-second tick; never turn an ADC error into 0%.
            ESP_LOGW(TAG, "Battery voltage unavailable; retaining last valid level");
        }
    }
    bool charging = false;
    s_battery_ctx.charging_known = read_charging(&charging);
    s_battery_ctx.last_charging = s_battery_ctx.charging_known && charging;
    if (!s_battery_ctx.charging_known) ESP_LOGW(TAG, "Charging state unavailable");
    if (old_percent != s_battery_ctx.last_percent || old_charging != s_battery_ctx.last_charging ||
        old_known != s_battery_ctx.charging_known || old_usb != s_battery_ctx.usb_connected ||
        old_usb_known != s_battery_ctx.usb_known) {
        app_event_battery_t data = {
            .percent = s_battery_ctx.last_percent, .charging = s_battery_ctx.last_charging,
            .charging_known = s_battery_ctx.charging_known,
            .usb_connected = s_battery_ctx.usb_known && s_battery_ctx.usb_connected,
            .usb_known = s_battery_ctx.usb_known,
        };
        app_event_fire(APP_EVENT_BATTERY_CHANGED, &data);
        ESP_LOGI(TAG, "battery changed: %d%% charging=%s", data.percent,
                 data.charging_known ? (data.charging ? "YES" : "NO") : "UNKNOWN");
    }
}

static void battery_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    battery_sample();
}

static esp_err_t init_adc(void)
{
    adc_unit_t unit;
    esp_err_t err = adc_oneshot_io_to_channel(DEEPV1_PIN_BATTERY_SENSE, &unit, &s_battery_ctx.channel);
    if (err != ESP_OK) return err;
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = unit};
    err = adc_oneshot_new_unit(&unit_cfg, &s_battery_ctx.adc);
    if (err != ESP_OK) return err;
    adc_oneshot_chan_cfg_t channel_cfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
    err = adc_oneshot_config_channel(s_battery_ctx.adc, s_battery_ctx.channel, &channel_cfg);
    if (err == ESP_OK) {
        adc_cali_curve_fitting_config_t cali_cfg = {
            .unit_id = unit, .chan = s_battery_ctx.channel,
            .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
        };
        err = adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_battery_ctx.cali);
    }
    if (err != ESP_OK) {
        adc_oneshot_del_unit(s_battery_ctx.adc);
        s_battery_ctx.adc = NULL;
        s_battery_ctx.cali = NULL;
    }
    return err;
}

void battery_init(void)
{
    if (s_battery_ctx.initialized) return;
    if (!s_battery_ctx.backend_set) {
        esp_err_t err = init_adc();
        if (err != ESP_OK) ESP_LOGE(TAG, "Battery ADC unavailable: %s", esp_err_to_name(err));
    }
    s_battery_ctx.timer = lv_timer_create(battery_timer_cb, BAT_STATUS_PERIOD_MS, NULL);
    if (!s_battery_ctx.timer) {
        if (s_battery_ctx.cali) adc_cali_delete_scheme_curve_fitting(s_battery_ctx.cali);
        if (s_battery_ctx.adc) adc_oneshot_del_unit(s_battery_ctx.adc);
        s_battery_ctx.adc = NULL;
        s_battery_ctx.cali = NULL;
        ESP_LOGE(TAG, "Cannot create battery sampler");
        return;
    }
    s_battery_ctx.initialized = true;
    battery_sample();
    ESP_LOGI(TAG, "Battery monitor ready: GPIO%d x2, voltage=5min charge=5s",
             DEEPV1_PIN_BATTERY_SENSE);
}

void battery_set_backend(const battery_backend_t *backend)
{
    if (s_battery_ctx.initialized) return;
    if (backend && backend->read_voltage_mv && backend->read_charging) {
        s_battery_ctx.backend = *backend;
        s_battery_ctx.backend_set = true;
    } else {
        memset(&s_battery_ctx.backend, 0, sizeof(s_battery_ctx.backend));
        s_battery_ctx.backend_set = false;
    }
}

int battery_get_percent(void) { return s_battery_ctx.last_percent; }
bool battery_is_charging(void) { return s_battery_ctx.last_charging; }
bool battery_charging_is_known(void) { return s_battery_ctx.charging_known; }
bool battery_usb_is_known(void) { return s_battery_ctx.usb_known; }
bool battery_usb_is_connected(void) { return s_battery_ctx.usb_known && s_battery_ctx.usb_connected; }
