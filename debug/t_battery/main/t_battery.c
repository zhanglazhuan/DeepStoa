// DeepStoa V1.1: design/DeepStoa_V1.1.pdf, sheets 2 and 4.
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_err.h"
#include "esp_log.h"
#include "aw9523.h"
#include "deepstoa_v1.h"

#define SAMPLES 32
#define SAMPLE_PERIOD_MS 2000
#define DIVIDER 2 // R10 = R11 = 2 MOhm; C4 = 100 nF.

static const char *TAG = "t_battery";
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t calibration;
static adc_channel_t channel;
static bool aw_ready;

// Approximate single-cell Li-ion OCV curve, matching the application service.
static int percent_from_mv(int mv)
{
    static const struct { int mv, percent; } curve[] = {
        {4200, 100}, {4000, 85}, {3900, 75}, {3800, 60},
        {3700, 40}, {3600, 20}, {3500, 10}, {3300, 0},
    };
    if (mv >= curve[0].mv) return 100;
    for (unsigned i = 1; i < sizeof(curve) / sizeof(curve[0]); ++i) {
        if (mv >= curve[i].mv)
            return curve[i].percent + (mv - curve[i].mv) *
                (curve[i - 1].percent - curve[i].percent) /
                (curve[i - 1].mv - curve[i].mv);
    }
    return 0;
}

static void sample(void)
{
    uint8_t port = 0;
    bool have_status = aw_ready && aw9523_read_port_checked(1, &port) == ESP_OK;
    // Q1 pulls USB_DETE low when USB is present; TP4056 CHAG is active low.
    bool usb = have_status && !(port & (1U << AW9523_GET_BIT(DEEPV1_AW_PIN_USB_DETECT)));
    bool charging = have_status && !(port & (1U << AW9523_GET_BIT(DEEPV1_AW_PIN_CHARGE)));
    if (have_status) {
        ESP_LOGI(TAG, "AW P1=0x%02x USB_DETE=%u CHAG=%u usb=%s charge_signal=%s charging=%s",
                 port, (port >> 0) & 1U, (port >> 1) & 1U,
                 usb ? "connected" : "absent", charging ? "active" : "inactive",
                 usb && charging ? "YES" : "NO");
    } else {
        ESP_LOGW(TAG, "charging=UNKNOWN; USB/charge status unavailable (AW9523 read failed)");
    }

    int raw_sum = 0, mv_sum = 0, count = 0, calibrated = 0;
    int raw_min = 4095, raw_max = 0;
    for (int i = 0; i < SAMPLES; ++i) {
        int raw;
        esp_err_t err = adc_oneshot_read(adc, channel, &raw);
        if (err == ESP_OK) {
            raw_sum += raw;
            if (raw < raw_min) raw_min = raw;
            if (raw > raw_max) raw_max = raw;
            ++count;
            int mv;
            if (calibration && adc_cali_raw_to_voltage(calibration, raw, &mv) == ESP_OK) {
                mv_sum += mv;
                ++calibrated;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!count) {
        ESP_LOGE(TAG, "ADC reads failed; connection/voltage/percent unknown");
        return;
    }
    ESP_LOGI(TAG, "ADC raw avg=%d min=%d max=%d samples=%d/%d",
             raw_sum / count, raw_min, raw_max, count, SAMPLES);
    if (!calibrated) {
        ESP_LOGW(TAG, "No calibrated samples; voltage and percent unavailable");
        return;
    }
    int sense_mv = (mv_sum + calibrated / 2) / calibrated;
    int battery_mv = (mv_sum * DIVIDER + calibrated / 2) / calibrated;
    const char *connection;
    if (battery_mv < 1000) connection = "ABSENT_OR_DEEPLY_DISCHARGED";
    else if (battery_mv < 2500) connection = "UNCERTAIN_LOW_VOLTAGE";
    else if (battery_mv > 4350) connection = "UNCERTAIN_HIGH_VOLTAGE";
    else if (!have_status || usb) connection = "UNCONFIRMED_USB_OR_UNKNOWN_POWER";
    else connection = "PRESENT_INFERRED";
    ESP_LOGI(TAG, "BAT_M=%d mV VBAT=%d mV battery=%s", sense_mv, battery_mv, connection);
    if (battery_mv >= 2500 && battery_mv <= 4350) {
        ESP_LOGI(TAG, "estimated_level=%d%% (voltage estimate; valid only with a battery attached)",
                 percent_from_mv(battery_mv));
    } else {
        ESP_LOGW(TAG, "estimated_level=N/A (voltage outside expected battery range)");
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "DeepStoa V1.1 battery diagnostic: GPIO%d, divider x%d",
             DEEPV1_PIN_BATTERY_SENSE, DIVIDER);
    ESP_LOGI(TAG, "No dedicated battery-present signal: USB can produce VBAT without a cell");
    adc_unit_t unit;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(DEEPV1_PIN_BATTERY_SENSE, &unit, &channel));
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = unit};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc));
    adc_oneshot_chan_cfg_t channel_cfg = {
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, channel, &channel_cfg));
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = unit, .chan = channel,
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    esp_err_t err = adc_cali_create_scheme_curve_fitting(&cali_cfg, &calibration);
    if (err != ESP_OK) {
        calibration = NULL;
        ESP_LOGW(TAG, "ADC calibration unavailable: %s; raw readings only", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "ADC unit=%d channel=%d (zero-based)", (int)unit, (int)channel);
    // Match t_microphone: unpowered codecs share SDA/SCL and can hold them low.
    gpio_config_t power_cfg = {
        .pin_bit_mask = 1ULL << DEEPV1_PIN_EN_POWER,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&power_cfg));
    ESP_ERROR_CHECK(gpio_set_level(DEEPV1_PIN_EN_POWER, 1));
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "EN_POWER GPIO%d HIGH before shared I2C initialization", DEEPV1_PIN_EN_POWER);
    err = aw9523_init(DEEPV1_I2C_PORT, DEEPV1_PIN_I2C_SDA, DEEPV1_PIN_I2C_SCL,
                     DEEPV1_PIN_IO_RESET, DEEPV1_AW9523_ADDR);
    aw_ready = err == ESP_OK;
    if (!aw_ready) ESP_LOGW(TAG, "AW9523 init failed: %s; continuing ADC test", esp_err_to_name(err));
    // The high-impedance divider and C4 need time to settle before sampling.
    vTaskDelay(pdMS_TO_TICKS(1000));
    TickType_t wake = xTaskGetTickCount();
    while (true) {
        sample();
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(SAMPLE_PERIOD_MS));
    }
}
