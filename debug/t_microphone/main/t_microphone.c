// Hardware routing: design/DeepStoa_V1.1.pdf, audio sheet.
// Architecture reference: xiaozhi-esp32 BoxAudioCodec / AfeAudioEngine.
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "aw9523.h"
#include "deepstoa_v1.h"

#define RATE 16000
#define RECORD_SECONDS 20
#define RECORD_SAMPLES (RATE * RECORD_SECONDS)
#define MUSIC_NOTE_SAMPLES (RATE / 4)
#define QUIET_SECONDS 5
#define MUSIC_SAMPLES (16 * MUSIC_NOTE_SAMPLES)
#define REF_GAIN_DB 24.0f
#define CAPTURE_STOPPED BIT0
#define RECORD_READY BIT1
#define PLAYBACK_STOPPED BIT2
static const char *TAG = "t_microphone";
static esp_codec_dev_handle_t input, output;
static const esp_afe_sr_iface_t *afe;
static esp_afe_sr_data_t *afe_data;
static int16_t *recording;
static int16_t *raw_recording;
static int16_t *music;
static i2s_chan_handle_t rx_channel;
static atomic_bool stop_capture;
static atomic_bool music_enabled;
static atomic_uint rx_overflows;
static EventGroupHandle_t events;

static bool rx_overflow_cb(i2s_chan_handle_t handle, i2s_event_data_t *event, void *ctx)
{
    atomic_fetch_add(&rx_overflows, 1);
    return false;
}

static void read_frames(int16_t *pcm, size_t frames)
{
    size_t bytes = 0;
    size_t wanted = frames * 4 * sizeof(int16_t);
    // The codec wrapper discards bytes_read; never feed a partial buffer to AFE.
    ESP_ERROR_CHECK(i2s_channel_read(rx_channel, pcm, wanted, &bytes, 2000));
    ESP_ERROR_CHECK(bytes == wanted ? ESP_OK : ESP_ERR_INVALID_SIZE);
}

static void audio_init(void)
{
    // Power the codecs before initializing their shared I2C bus.
    gpio_config_t power_conf = {
        .pin_bit_mask = 1ULL << DEEPV1_PIN_EN_POWER,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&power_conf));
    ESP_ERROR_CHECK(gpio_set_level(DEEPV1_PIN_EN_POWER, 1));
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "EN_POWER GPIO%d HIGH before shared I2C initialization",
        DEEPV1_PIN_EN_POWER);

    ESP_ERROR_CHECK(aw9523_init(DEEPV1_I2C_PORT, DEEPV1_PIN_I2C_SDA,
        DEEPV1_PIN_I2C_SCL, DEEPV1_PIN_IO_RESET, DEEPV1_AW9523_ADDR));
    aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    i2c_master_bus_handle_t bus = aw9523_get_i2c_bus();
    ESP_ERROR_CHECK(i2c_master_probe(bus, 0x18, 100));
    ESP_ERROR_CHECK(i2c_master_probe(bus, 0x40, 100));

    i2s_chan_handle_t tx, rx;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG((i2s_port_t)DEEPV1_I2S_PORT, I2S_ROLE_MASTER);
    chan.auto_clear = true;
    // Buffer short scheduling stalls; sustained slow processing is still reported.
    chan.dma_desc_num = 12;
    chan.dma_frame_num = 256;
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, &rx));
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = DEEPV1_PIN_I2S_MCLK, .bclk = DEEPV1_PIN_I2S_BCLK,
            .ws = DEEPV1_PIN_I2S_LRCLK, .dout = DEEPV1_PIN_I2S_TX, .din = I2S_GPIO_UNUSED},
    };
    i2s_tdm_config_t tdm = {
        .clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
            I2S_SLOT_MODE_STEREO, I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3),
        .gpio_cfg = {.mclk = DEEPV1_PIN_I2S_MCLK, .bclk = DEEPV1_PIN_I2S_BCLK,
            .ws = DEEPV1_PIN_I2S_LRCLK, .dout = I2S_GPIO_UNUSED, .din = DEEPV1_PIN_I2S_RX},
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &std));
    ESP_ERROR_CHECK(i2s_channel_init_tdm_mode(rx, &tdm));
    rx_channel = rx;
    i2s_event_callbacks_t callbacks = {.on_recv_q_ovf = rx_overflow_cb};
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(rx, &callbacks, NULL));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
    ESP_ERROR_CHECK(i2s_channel_enable(rx));

    audio_codec_i2s_cfg_t data_cfg = {.port = DEEPV1_I2S_PORT, .tx_handle = tx, .rx_handle = rx};
    const audio_codec_data_if_t *data = audio_codec_new_i2s_data(&data_cfg);
    assert(data);
    // esp_codec_dev uses 8-bit addresses, unlike i2c_master_probe above.
    audio_codec_i2c_cfg_t ctrl_cfg = {.port = DEEPV1_I2C_PORT,
        .addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = bus};
    const audio_codec_ctrl_if_t *dac_ctrl = audio_codec_new_i2c_ctrl(&ctrl_cfg);
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    assert(dac_ctrl && gpio);
    es8311_codec_cfg_t dac_cfg = {.ctrl_if = dac_ctrl, .gpio_if = gpio,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC, .pa_pin = -1, .use_mclk = true,
        .hw_gain = {.pa_voltage = 4.5, .codec_dac_voltage = 3.3}};
    const audio_codec_if_t *dac = es8311_codec_new(&dac_cfg);
    assert(dac);
    esp_codec_dev_cfg_t dev = {.dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = dac, .data_if = data};
    output = esp_codec_dev_new(&dev);
    assert(output);
    ctrl_cfg.addr = ES7210_CODEC_DEFAULT_ADDR;
    const audio_codec_ctrl_if_t *adc_ctrl = audio_codec_new_i2c_ctrl(&ctrl_cfg);
    assert(adc_ctrl);
    es7210_codec_cfg_t adc_cfg = {.ctrl_if = adc_ctrl,
        .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3 | ES7210_SEL_MIC4};
    const audio_codec_if_t *adc = es7210_codec_new(&adc_cfg);
    assert(adc);
    dev.dev_type = ESP_CODEC_DEV_TYPE_IN;
    dev.codec_if = adc;
    input = esp_codec_dev_new(&dev);
    assert(input);
    esp_codec_dev_sample_info_t format = {.bits_per_sample = 16, .channel = 4, .sample_rate = RATE};
    ESP_ERROR_CHECK(esp_codec_dev_open(input, &format));
    // Gain masks use physical ADC numbering, NOT serial TDM slot numbering.
    ESP_ERROR_CHECK(esp_codec_dev_set_in_channel_gain(input, 0x03, 24.0f));
    ESP_ERROR_CHECK(esp_codec_dev_set_in_channel_gain(input, 0x04, REF_GAIN_DB));
    ESP_ERROR_CHECK(esp_codec_dev_set_in_channel_gain(input, 0x08, 0.0f));
    format.channel = 1;
    ESP_ERROR_CHECK(esp_codec_dev_open(output, &format));
    ESP_ERROR_CHECK(esp_codec_dev_set_out_vol(output, 55));
    ESP_ERROR_CHECK(esp_codec_dev_set_out_mute(output, false));
    ESP_LOGI(TAG, "16kHz: TX=GPIO%d RX=GPIO%d; MIC1/MIC2 gain=24dB REF MIC3=%.1fdB; AEC uses MIC1 + MIC3",
        DEEPV1_PIN_I2S_TX, DEEPV1_PIN_I2S_RX, (double)REF_GAIN_DB);
    const uint8_t registers[] = {0x01, 0x02, 0x07, 0x08, 0x11, 0x12, 0x14, 0x15,
        0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c};
    for (size_t i = 0; i < sizeof(registers); ++i) {
        int value = 0;
        ESP_ERROR_CHECK(esp_codec_dev_read_reg(input, registers[i], &value));
        ESP_LOGI(TAG, "ES7210 reg[0x%02x]=0x%02x", registers[i], value);
    }
}

typedef struct { int64_t sum; uint64_t square; unsigned count, clipped; int peak; } meter_t;
static void meter_add(meter_t *m, int16_t value)
{
    int magnitude = abs((int)value);
    m->sum += value;
    m->square += (int32_t)value * (int32_t)value;
    m->count++;
    m->clipped += magnitude >= 32760;
    if (magnitude > m->peak) m->peak = magnitude;
}
static void meter_log(const char *name, meter_t *m)
{
    if (!m->count) return;
    double dc = (double)m->sum / m->count;
    double rms = sqrt(fmax(0, (double)m->square / m->count - dc * dc));
    ESP_LOGI(TAG, "%s AC_RMS=%.1f dBFS=%.1f DC=%.1f peak=%d clip=%u",
        name, rms, 20 * log10(fmax(rms, 0.001) / 32768), dc, m->peak, m->clipped);
    *m = (meter_t){0};
}

static void capture_task(void *arg)
{
    int n = afe->get_feed_chunksize(afe_data);
    int16_t *raw = malloc(n * 4 * sizeof(int16_t));
    int16_t *mr = malloc(n * 2 * sizeof(int16_t));
    assert(raw && mr);
    meter_t meters[4] = {0};
    const char *names[] = {"MIC1(slot0)", "REF_MIC3(slot1)", "MIC2(slot2)", "NC_MIC4(slot3)"};
    unsigned samples = 0;
    size_t raw_recorded = 0;
    int64_t feed_total_us = 0, feed_max_us = 0;
    unsigned feed_calls = 0;
    while (!atomic_load(&stop_capture)) {
        read_frames(raw, n);
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < 4; ++j) meter_add(&meters[j], raw[i * 4 + j]);
            // ES7210 order: MIC1, MIC3, MIC2, MIC4. Isolate AEC with M,R;
            // MIC2 is metered but excluded until its signal path is verified.
            mr[i * 2] = raw[i * 4];
            mr[i * 2 + 1] = raw[i * 4 + 1];
            if (raw_recorded < RECORD_SAMPLES) {
                raw_recording[raw_recorded++] = raw[i * 4];
            }
        }
        int64_t feed_start = esp_timer_get_time();
        afe->feed(afe_data, mr);
        int64_t feed_us = esp_timer_get_time() - feed_start;
        feed_total_us += feed_us;
        if (feed_us > feed_max_us) feed_max_us = feed_us;
        ++feed_calls;
        samples += n;
        if (samples >= RATE) {
            for (int j = 0; j < 4; ++j) meter_log(names[j], &meters[j]);
            ESP_LOGI(TAG, "AFE_FEED avg=%lld max=%lld us; chunk budget=%d us",
                (long long)(feed_total_us / feed_calls), (long long)feed_max_us, n * 1000000 / RATE);
            feed_total_us = feed_max_us = 0;
            feed_calls = 0;
            samples = 0;
        }
    }
    free(raw);
    free(mr);
    xEventGroupSetBits(events, CAPTURE_STOPPED);
    vTaskDelete(NULL);
}

// Locally synthesized melody: no network, SD card or audio decoder required.
// The board routes ES8311's analog output back to ES7210 MIC3 (the R channel).
static void music_init(void)
{
    // Original repeating C-major phrase, one note per quarter second.
    static const float notes[] = {
        261.63f, 329.63f, 392.00f, 523.25f, 440.00f, 392.00f, 329.63f, 293.66f,
        349.23f, 440.00f, 523.25f, 659.25f, 587.33f, 493.88f, 392.00f, 293.66f,
    };
    music = heap_caps_malloc(MUSIC_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(music);
    float phase = 0;
    const float tau = 6.28318530718f;
    for (size_t sample = 0; sample < MUSIC_SAMPLES; ++sample) {
        size_t note = (sample / MUSIC_NOTE_SAMPLES) % (sizeof(notes) / sizeof(notes[0]));
        unsigned position = sample % MUSIC_NOTE_SAMPLES;
        // Short attack/release avoids clicks; harmonics give a richer reference.
        float envelope = fminf(1.0f, (float)position / 160.0f) *
            fminf(1.0f, (float)(MUSIC_NOTE_SAMPLES - position) / 640.0f);
        music[sample] = (int16_t)(3000.0f * envelope *
            (sinf(phase) + 0.3f * sinf(2 * phase) + 0.15f * sinf(3 * phase)));
        phase += tau * notes[note] / RATE;
        if (phase >= tau) phase -= tau;
    }
}

static void playback_task(void *arg)
{
    int16_t pcm[320];
    size_t sample = 0;
    while (!atomic_load(&stop_capture)) {
        if (atomic_load(&music_enabled)) {
            memcpy(pcm, music + sample, sizeof(pcm));
            sample = (sample + 320) % MUSIC_SAMPLES;
        } else {
            memset(pcm, 0, sizeof(pcm));
        }
        ESP_ERROR_CHECK(esp_codec_dev_write(output, pcm, sizeof(pcm)));
    }
    int16_t silence[320] = {0};
    for (int i = 0; i < 20; ++i) ESP_ERROR_CHECK(esp_codec_dev_write(output, silence, sizeof(silence)));
    aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 0);
    xEventGroupSetBits(events, PLAYBACK_STOPPED);
    vTaskDelete(NULL);
}

static void reference_probe(void)
{
    int16_t pcm[320 * 4];
    double rms[2][4];
    // Discard startup DMA backlog before measuring the two playback states.
    for (int i = 0; i < 16; ++i) {
        size_t bytes = 0;
        esp_err_t ret = i2s_channel_read(rx_channel, pcm, sizeof(pcm), &bytes, 0);
        if (ret == ESP_ERR_TIMEOUT || bytes == 0) break;
        ESP_ERROR_CHECK(ret);
    }
    for (int stage = 0; stage < 2; ++stage) {
        meter_t meters[4] = {0};
        atomic_store(&music_enabled, stage != 0);
        aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, stage != 0);
        // First second allows queued playback/capture and analog paths to settle.
        for (int block = 0; block < 50; ++block) read_frames(pcm, 320);
        int64_t start = esp_timer_get_time();
        unsigned overflows = atomic_load(&rx_overflows);
        for (int block = 0; block < 50; ++block) {
            read_frames(pcm, 320);
            for (int i = 0; i < 320; ++i) {
                for (int slot = 0; slot < 4; ++slot) meter_add(&meters[slot], pcm[i * 4 + slot]);
            }
        }
        ESP_LOGI(TAG, "REF_PROBE %s: 16000 frames in %lld ms, RX queue overflows=%u",
            stage ? "MUSIC_ON" : "MUSIC_OFF", (long long)((esp_timer_get_time() - start) / 1000),
            atomic_load(&rx_overflows) - overflows);
        for (int slot = 0; slot < 4; ++slot) {
            double dc = (double)meters[slot].sum / meters[slot].count;
            rms[stage][slot] = sqrt(fmax(0, (double)meters[slot].square / meters[slot].count - dc * dc));
            char name[24];
            snprintf(name, sizeof(name), "PROBE slot%d", slot);
            meter_log(name, &meters[slot]);
        }
    }
    for (int slot = 0; slot < 4; ++slot) {
        ESP_LOGI(TAG, "REF_PROBE slot%d music/off=%.1f dB", slot,
            20 * log10(fmax(rms[1][slot], 0.001) / fmax(rms[0][slot], 0.001)));
    }
    if (rms[1][1] < 2 * fmax(rms[0][1], 1.0)) {
        ESP_LOGW(TAG, "REF_UNVERIFIED: expected reference slot1 rises <6 dB with music. Check slot mapping and MIC3 loopback; do not treat this run as an AEC pass.");
    }
}

static void fetch_task(void *arg)
{
    meter_t meter = {0};
    size_t recorded = 0;
    unsigned reported_seconds = 0;
    while (true) {
        afe_fetch_result_t *r = afe->fetch_with_delay(afe_data, pdMS_TO_TICKS(2000));
        if (!r || r->ret_value == ESP_FAIL || !r->data) {
            if (atomic_load(&stop_capture) &&
                (xEventGroupGetBits(events) & CAPTURE_STOPPED)) break;
            ESP_LOGE(TAG, "AFE fetch failed/timeout; check capture task and clocks");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (recorded < RECORD_SAMPLES) {
            size_t count = r->data_size / sizeof(int16_t);
            if (count > RECORD_SAMPLES - recorded) count = RECORD_SAMPLES - recorded;
            memcpy(recording + recorded, r->data, count * sizeof(int16_t));
            recorded += count;
            unsigned seconds = recorded / RATE;
            if (seconds != reported_seconds) {
                ESP_LOGI(TAG, "Recording %u/%d seconds", seconds, RECORD_SECONDS);
                reported_seconds = seconds;
                if (seconds == QUIET_SECONDS) {
                    ESP_LOGI(TAG, "DOUBLE TALK: speak now while the music continues (%d seconds)",
                        RECORD_SECONDS - QUIET_SECONDS);
                }
            }
            if (recorded == RECORD_SAMPLES) atomic_store(&stop_capture, true);
        }
        for (int i = 0; i < r->data_size / sizeof(int16_t); ++i) meter_add(&meter, r->data[i]);
        if (meter.count >= RATE) meter_log("AEC_OUT", &meter);
        // Drain remaining AFE output until the producer has stopped. This avoids
        // leaving the producer blocked in feed() when the recording is full.
        if (atomic_load(&stop_capture) &&
            (xEventGroupGetBits(events) & CAPTURE_STOPPED)) break;
    }
    xEventGroupSetBits(events, RECORD_READY);
    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== DeepStoa microphone + hardware-reference AEC test ===");
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 2 * 1024 * 1024) {
        ESP_LOGE(TAG, "AEC requires working PSRAM; run debug/t_psram first");
        return;
    }
    afe_config_t *cfg = afe_config_init("MR", NULL, AFE_TYPE_FD, AFE_MODE_HIGH_PERF);
    assert(cfg);
    cfg->aec_init = true;
    cfg->aec_mode = AEC_MODE_FD_HIGH_PERF;
    cfg->aec_filter_length = 4;
    cfg->aec_nlp_level = AEC_NLP_LEVEL_VERYAGGR;
    cfg->se_init = false;
    cfg->ns_init = false;
    cfg->vad_init = false;
    cfg->wakenet_init = false;
    cfg->agc_init = false;
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    ESP_LOGI(TAG, "AEC isolated trial: MR, SE off, FD_HIGH_PERF, filter=%d, NLP=VERYAGGR; compare RAW and CLEANED playback",
        cfg->aec_filter_length);
    afe = esp_afe_handle_from_config(cfg);
    assert(afe);
    afe_data = afe->create_from_config(cfg);
    afe_config_free(cfg);
    assert(afe_data);
    assert(afe->get_feed_channel_num(afe_data) == 2);
    afe->print_pipeline(afe_data);
    audio_init();
    recording = heap_caps_malloc(RECORD_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    raw_recording = heap_caps_malloc(RECORD_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(recording && raw_recording);
    events = xEventGroupCreate();
    assert(events);
    music_init();
    ESP_LOGI(TAG, "REFERENCE CHECK: stay quiet during music off/on measurements");
    assert(xTaskCreatePinnedToCore(playback_task, "far_end_play", 4096, NULL, 5, NULL, 0) == pdPASS);
    reference_probe();
    ESP_LOGI(TAG, "feed=%d fetch=%d; AEC_OUT is diagnostic level, not an ERLE measurement",
        afe->get_feed_chunksize(afe_data), afe->get_fetch_chunksize(afe_data));
    ESP_LOGI(TAG, "Music continues: stay quiet for the first %d seconds of recording.", QUIET_SECONDS);
    ESP_LOGI(TAG, "DUPLEX START: %d seconds of music; stay quiet until DOUBLE TALK", RECORD_SECONDS);
    aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
    assert(xTaskCreatePinnedToCore(fetch_task, "aec_fetch", 6144, NULL, 5, NULL, 0) == pdPASS);
    assert(xTaskCreatePinnedToCore(capture_task, "mic_feed", 6144, NULL, 6, NULL, 1) == pdPASS);
    int64_t capture_start = esp_timer_get_time();
    unsigned capture_overflows = atomic_load(&rx_overflows);
    EventBits_t done = xEventGroupWaitBits(events, RECORD_READY | CAPTURE_STOPPED | PLAYBACK_STOPPED,
        pdFALSE, pdTRUE, pdMS_TO_TICKS(35000));
    if ((done & (RECORD_READY | CAPTURE_STOPPED | PLAYBACK_STOPPED)) !=
        (RECORD_READY | CAPTURE_STOPPED | PLAYBACK_STOPPED)) {
        ESP_LOGE(TAG, "Duplex test timed out; reset and check capture/AEC/playback logs.");
        atomic_store(&stop_capture, true);
        aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 0);
        return;
    }
    ESP_ERROR_CHECK(esp_codec_dev_close(input));
    ESP_LOGI(TAG, "DUPLEX timing: %lld ms including drain; RX queue overflows=%u",
        (long long)((esp_timer_get_time() - capture_start) / 1000),
        atomic_load(&rx_overflows) - capture_overflows);
    if (atomic_load(&rx_overflows) != capture_overflows) {
        ESP_LOGW(TAG, "CAPTURE_INVALID: RX frames were lost. Playback is diagnostic only; fix real-time processing before judging AEC.");
    }
    ESP_LOGI(TAG, "DUPLEX DONE: captured %d samples of AEC output during far-end playback", RECORD_SAMPLES);
    int16_t silence[320] = {0};
    int16_t *captures[] = {raw_recording, recording};
    const char *labels[] = {"PLAY RAW MIC1: music + near-end voice before AEC",
        "PLAY CLEANED CAPTURE: compare music suppression and voice clarity"};
    for (size_t pass = 0; pass < 2; ++pass) {
        ESP_LOGI(TAG, "%s", labels[pass]);
        aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
        for (size_t offset = 0; offset < RECORD_SAMPLES; offset += 320) {
            ESP_ERROR_CHECK(esp_codec_dev_write(output, captures[pass] + offset, 320 * sizeof(int16_t)));
        }
        for (int i = 0; i < 20; ++i) ESP_ERROR_CHECK(esp_codec_dev_write(output, silence, sizeof(silence)));
        aw9523_set_pin(DEEPV1_AW_PIN_AP_EN, 0);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_ERROR_CHECK(esp_codec_dev_close(output));
    afe->destroy(afe_data);
    free(recording);
    free(raw_recording);
    free(music);
    vEventGroupDelete(events);
    ESP_LOGI(TAG, "TEST DONE. Press RESET to record again.");
}
