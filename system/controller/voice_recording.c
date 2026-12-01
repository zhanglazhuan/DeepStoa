// Board capture session: MIC1 + MIC3 hardware reference, verified in t_microphone.
#include "voice_recording.h"
#include "board_audio.h"
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_log.h"

#define RATE VOICE_RECORDING_SAMPLE_RATE
#define MAX_SAMPLES (RATE * VOICE_RECORDING_MAX_SECONDS)
typedef struct {
    const esp_afe_sr_iface_t *afe;
    esp_afe_sr_data_t *context;
    int16_t *recording, *raw, *mr;
    atomic_bool stop_requested, producer_done, consumer_done;
    atomic_uint sample_count, peak;
    atomic_int result;
    bool active;
} voice_recording_ctx_t;

static voice_recording_ctx_t s_voice_recording_ctx;

static void feed_task(void *arg)
{
    int frames = s_voice_recording_ctx.afe->get_feed_chunksize(s_voice_recording_ctx.context);
    while (!atomic_load(&s_voice_recording_ctx.stop_requested)) {
        esp_err_t err = board_audio_read(s_voice_recording_ctx.raw, frames);
        if (err != ESP_OK) {
            atomic_store(&s_voice_recording_ctx.result, err); atomic_store(&s_voice_recording_ctx.stop_requested, true); break;
        }
        if (board_audio_rx_overflows()) {
            ESP_LOGE("voice_recording", "RX queue overflow: capture is discontinuous");
            atomic_store(&s_voice_recording_ctx.result, ESP_ERR_INVALID_SIZE);
            atomic_store(&s_voice_recording_ctx.stop_requested, true);
            break;
        }
        board_audio_to_mr(s_voice_recording_ctx.raw, s_voice_recording_ctx.mr, frames);
        s_voice_recording_ctx.afe->feed(s_voice_recording_ctx.context, s_voice_recording_ctx.mr);
    }
    if (board_audio_rx_overflows()) atomic_store(&s_voice_recording_ctx.result, ESP_ERR_INVALID_SIZE);
    atomic_store(&s_voice_recording_ctx.producer_done, true);
    vTaskDelete(NULL);
}
static void fetch_task(void *arg)
{
    unsigned timeouts = 0;
    while (true) {
        afe_fetch_result_t *r = s_voice_recording_ctx.afe->fetch_with_delay(s_voice_recording_ctx.context, pdMS_TO_TICKS(200));
        bool valid = r && r->ret_value != ESP_FAIL && r->data && r->data_size > 0;
        if (valid) {
            timeouts = 0;
            size_t have = atomic_load(&s_voice_recording_ctx.sample_count);
            size_t n = r->data_size / sizeof(int16_t);
            if (n > MAX_SAMPLES - have) n = MAX_SAMPLES - have;
            memcpy(s_voice_recording_ctx.recording + have, r->data, n * sizeof(int16_t));
            unsigned level = 0;
            for (size_t i = 0; i < n; ++i) {
                unsigned value = abs((int)r->data[i]);
                if (value > level) level = value;
            }
            atomic_store(&s_voice_recording_ctx.peak, level * 100 / 32768);
            atomic_store(&s_voice_recording_ctx.sample_count, have + n);
            if (have + n == MAX_SAMPLES) atomic_store(&s_voice_recording_ctx.stop_requested, true);
        } else if (!atomic_load(&s_voice_recording_ctx.stop_requested) && ++timeouts >= 10) {
            atomic_store(&s_voice_recording_ctx.result, ESP_FAIL);
            atomic_store(&s_voice_recording_ctx.stop_requested, true);
        }
        // Drain the tail too: s_voice_recording_ctx.producer_done does not mean AFE output is empty.
        if (atomic_load(&s_voice_recording_ctx.producer_done) && !valid) break;
    }
    atomic_store(&s_voice_recording_ctx.consumer_done, true);
    vTaskDelete(NULL);
}

esp_err_t voice_recording_start(void)
{
    if (s_voice_recording_ctx.active) return ESP_ERR_INVALID_STATE;
    esp_err_t err = board_audio_open(true, RATE, 1);
    if (err != ESP_OK) return err; // Another playback/capture owner keeps its session.
    s_voice_recording_ctx.active = true;
    atomic_store(&s_voice_recording_ctx.stop_requested, false); atomic_store(&s_voice_recording_ctx.producer_done, false);
    atomic_store(&s_voice_recording_ctx.consumer_done, false); atomic_store(&s_voice_recording_ctx.sample_count, 0);
    atomic_store(&s_voice_recording_ctx.peak, 0); atomic_store(&s_voice_recording_ctx.result, ESP_OK);
    afe_config_t *cfg = afe_config_init("MR", NULL, AFE_TYPE_FD, AFE_MODE_HIGH_PERF);
    if (!cfg) { err = ESP_ERR_NO_MEM; goto fail; }
    cfg->aec_init = true;
    cfg->aec_mode = AEC_MODE_FD_HIGH_PERF;
    cfg->aec_filter_length = 4;
    cfg->se_init = false;
    cfg->aec_nlp_level = AEC_NLP_LEVEL_VERYAGGR;
    cfg->ns_init = false; cfg->vad_init = false; cfg->wakenet_init = false; cfg->agc_init = false;
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    s_voice_recording_ctx.afe = esp_afe_handle_from_config(cfg);
    s_voice_recording_ctx.context = s_voice_recording_ctx.afe ? s_voice_recording_ctx.afe->create_from_config(cfg) : NULL;
    afe_config_free(cfg);
    if (!s_voice_recording_ctx.context) { err = ESP_ERR_NO_MEM; goto fail; }
    if (s_voice_recording_ctx.afe->get_feed_channel_num(s_voice_recording_ctx.context) != 2) { err = ESP_ERR_INVALID_STATE; goto fail; }
    size_t frames = s_voice_recording_ctx.afe->get_feed_chunksize(s_voice_recording_ctx.context);
    s_voice_recording_ctx.recording = heap_caps_malloc(MAX_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_voice_recording_ctx.raw = malloc(frames * 4 * sizeof(int16_t));
    s_voice_recording_ctx.mr = malloc(frames * 2 * sizeof(int16_t));
    if (!s_voice_recording_ctx.recording || !s_voice_recording_ctx.raw || !s_voice_recording_ctx.mr) { err = ESP_ERR_NO_MEM; goto fail; }
    s_voice_recording_ctx.afe->print_pipeline(s_voice_recording_ctx.context);
    err = board_audio_reset_capture();
    if (err != ESP_OK) goto fail;
    // Start the consumer first, as in t_microphone. It must never be deleted
    // while the producer can still be in feed().
    if (xTaskCreatePinnedToCore(fetch_task, "aec_fetch", 6144, NULL, 5, NULL, 0) != pdPASS) {
        err = ESP_ERR_NO_MEM; goto fail;
    }
    // Unicore firmware only exposes Core 0, even on a dual-core ESP32-S3.
    // Preserve the separate feed core when FreeRTOS has both cores enabled.
    const BaseType_t feed_core = configNUM_CORES > 1 ? 1 : 0;
    if (xTaskCreatePinnedToCore(feed_task, "mic_feed", 6144, NULL, 6, NULL, feed_core) != pdPASS) {
        atomic_store(&s_voice_recording_ctx.result, ESP_ERR_NO_MEM);
        atomic_store(&s_voice_recording_ctx.stop_requested, true); atomic_store(&s_voice_recording_ctx.producer_done, true);
        // Consumer finishes asynchronously; the UI will deliver the error.
    }
    return ESP_OK;
fail:
    atomic_store(&s_voice_recording_ctx.producer_done, true); atomic_store(&s_voice_recording_ctx.consumer_done, true);
    voice_recording_release();
    return err;
}
void voice_recording_stop(void) { atomic_store(&s_voice_recording_ctx.stop_requested, true); }
bool voice_recording_is_active(void) { return s_voice_recording_ctx.active; }
bool voice_recording_done(void)
{ return s_voice_recording_ctx.active && atomic_load(&s_voice_recording_ctx.producer_done) && atomic_load(&s_voice_recording_ctx.consumer_done); }
const int16_t *voice_recording_pcm(size_t *samples)
{ if (samples) *samples = atomic_load(&s_voice_recording_ctx.sample_count); return voice_recording_done() ? s_voice_recording_ctx.recording : NULL; }
uint32_t voice_recording_elapsed_ms(void) { return atomic_load(&s_voice_recording_ctx.sample_count) * 1000 / RATE; }
uint8_t voice_recording_level(void) { return atomic_load(&s_voice_recording_ctx.peak); }
esp_err_t voice_recording_result(void) { return atomic_load(&s_voice_recording_ctx.result); }
esp_err_t voice_recording_write(int16_t *pcm, size_t samples)
{
    if (!s_voice_recording_ctx.active || atomic_load(&s_voice_recording_ctx.stop_requested)) return ESP_ERR_INVALID_STATE;
    if (!pcm || !samples || samples > 8192) return ESP_ERR_INVALID_ARG;
    board_audio_set_amplifier(true);
    return board_audio_write(pcm, samples);
}
esp_err_t voice_recording_volume(unsigned volume)
{
    return s_voice_recording_ctx.active ? board_audio_volume(volume) : ESP_ERR_INVALID_STATE;
}
void voice_recording_release(void)
{
    if (!voice_recording_done()) return;
    if (s_voice_recording_ctx.context) { s_voice_recording_ctx.afe->destroy(s_voice_recording_ctx.context); s_voice_recording_ctx.context = NULL; }
    free(s_voice_recording_ctx.recording); s_voice_recording_ctx.recording = NULL; free(s_voice_recording_ctx.raw); s_voice_recording_ctx.raw = NULL; free(s_voice_recording_ctx.mr); s_voice_recording_ctx.mr = NULL;
    board_audio_close(); s_voice_recording_ctx.active = false;
}
