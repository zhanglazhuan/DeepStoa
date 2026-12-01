// PCM WAV playback on the verified DeepStoa codec path. All public calls
// and callbacks run on the LVGL thread; only the worker touches streaming I/O.
#include "audio_out.h"
#include "board_audio.h"
#include "pcm_wav.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lvgl.h"

typedef struct {
    SemaphoreHandle_t lock;
    TaskHandle_t worker;
    lv_timer_t *timer;
    FILE *file;
    bool available, owns_codec;
    atomic_bool playing;
    unsigned channels, rate;
    uint32_t data_offset, data_bytes, consumed;
    atomic_uint position_ms, duration_ms;
    uint8_t volume;
    atomic_int pending_error;
    atomic_bool pending_end;
    audio_out_eot_cb_t on_end;
    audio_out_err_cb_t on_error;
    void *callback_user;
} audio_out_ctx_t;

static audio_out_ctx_t s_audio_out_ctx = {.volume = 55};

static void close_locked(void)
{
    s_audio_out_ctx.playing = false;
    if (s_audio_out_ctx.file) { fclose(s_audio_out_ctx.file); s_audio_out_ctx.file = NULL; }
    if (s_audio_out_ctx.owns_codec) { board_audio_close(); s_audio_out_ctx.owns_codec = false; }
}

static void playback_task(void *arg)
{
    int16_t pcm[512];
    for (;;) {
        xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY);
        if (s_audio_out_ctx.playing && s_audio_out_ctx.file) {
            size_t bytes = s_audio_out_ctx.data_bytes - s_audio_out_ctx.consumed;
            if (bytes > sizeof(pcm)) bytes = sizeof(pcm);
            if (bytes == 0) {
                // Drain the DMA tail with silence before disabling the amp.
                memset(pcm, 0, sizeof(pcm));
                for (int i = 0; i < 4; ++i) {
                    if (board_audio_write(pcm, 512) != ESP_OK) { s_audio_out_ctx.pending_error = AUDIO_ERR_IO; break; }
                }
                s_audio_out_ctx.pending_end = s_audio_out_ctx.pending_error == AUDIO_OK;
                close_locked();
            } else if (fread(pcm, 1, bytes, s_audio_out_ctx.file) != bytes) {
                s_audio_out_ctx.pending_error = AUDIO_ERR_IO;
                close_locked();
            } else {
                // ES8311 is a mono DAC. Mix both s_audio_out_ctx.file s_audio_out_ctx.channels so right-only
                // content is audible, then let the codec data interface pack I2S.
                size_t frames = bytes / (s_audio_out_ctx.channels * 2);
                if (s_audio_out_ctx.channels == 2) {
                    for (size_t i = 0; i < frames; ++i)
                        pcm[i] = ((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2;
                }
                if (board_audio_write(pcm, frames) != ESP_OK) {
                    s_audio_out_ctx.pending_error = AUDIO_ERR_IO; close_locked();
                } else {
                    s_audio_out_ctx.consumed += bytes;
                    atomic_store(&s_audio_out_ctx.position_ms, (uint64_t)s_audio_out_ctx.consumed * 1000 / (s_audio_out_ctx.rate * s_audio_out_ctx.channels * 2));
                }
            }
        }
        bool busy = s_audio_out_ctx.playing;
        xSemaphoreGive(s_audio_out_ctx.lock);
        if (!busy) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        else taskYIELD();
    }
}

static void dispatch(lv_timer_t *t)
{
    audio_err_t err = atomic_exchange(&s_audio_out_ctx.pending_error, AUDIO_OK);
    bool end = atomic_exchange(&s_audio_out_ctx.pending_end, false);
    if (err != AUDIO_OK && s_audio_out_ctx.on_error) s_audio_out_ctx.on_error(err, s_audio_out_ctx.callback_user);
    else if (end && s_audio_out_ctx.on_end) s_audio_out_ctx.on_end(s_audio_out_ctx.callback_user);
}

esp_err_t audio_out_init(void)
{
    if (s_audio_out_ctx.worker) return ESP_OK;
    s_audio_out_ctx.lock = xSemaphoreCreateMutex();
    if (!s_audio_out_ctx.lock) return ESP_ERR_NO_MEM;
    if (xTaskCreate(playback_task, "audio_play", 4096, NULL, 4, &s_audio_out_ctx.worker) != pdPASS) {
        vSemaphoreDelete(s_audio_out_ctx.lock); s_audio_out_ctx.lock = NULL; return ESP_ERR_NO_MEM;
    }
    s_audio_out_ctx.timer = lv_timer_create(dispatch, 50, NULL);
    if (!s_audio_out_ctx.timer) { vTaskDelete(s_audio_out_ctx.worker); s_audio_out_ctx.worker = NULL; vSemaphoreDelete(s_audio_out_ctx.lock); s_audio_out_ctx.lock = NULL; return ESP_ERR_NO_MEM; }
    // Probe the actual DAC at startup; no fake availability or playback clock.
    esp_err_t err = board_audio_open(false, 44100, 2);
    s_audio_out_ctx.available = err == ESP_OK;
    if (s_audio_out_ctx.available) board_audio_close();
    return err;
}
void audio_out_stop(void)
{
    if (!s_audio_out_ctx.lock) return;
    xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY);
    close_locked(); s_audio_out_ctx.pending_error = AUDIO_OK; s_audio_out_ctx.pending_end = false;
    atomic_store(&s_audio_out_ctx.position_ms, 0); atomic_store(&s_audio_out_ctx.duration_ms, 0);
    xSemaphoreGive(s_audio_out_ctx.lock);
}
void audio_out_deinit(void)
{
    audio_out_stop();
    if (s_audio_out_ctx.timer) { lv_timer_delete(s_audio_out_ctx.timer); s_audio_out_ctx.timer = NULL; }
    if (s_audio_out_ctx.worker) { vTaskDelete(s_audio_out_ctx.worker); s_audio_out_ctx.worker = NULL; }
    if (s_audio_out_ctx.lock) { vSemaphoreDelete(s_audio_out_ctx.lock); s_audio_out_ctx.lock = NULL; }
    s_audio_out_ctx.available = false; s_audio_out_ctx.on_end = NULL; s_audio_out_ctx.on_error = NULL;
}
bool audio_out_is_available(void) { return s_audio_out_ctx.available; }
void audio_out_set_callbacks(audio_out_eot_cb_t end, audio_out_err_cb_t err, void *user)
{ s_audio_out_ctx.on_end = end; s_audio_out_ctx.on_error = err; s_audio_out_ctx.callback_user = user; }
bool audio_out_ext_supported(const char *path)
{ const char *dot = path ? strrchr(path, '.') : NULL; return dot && !strcasecmp(dot, ".wav"); }
audio_err_t audio_out_open(const char *path, uint32_t *duration)
{
    if (!s_audio_out_ctx.available) return AUDIO_ERR_INIT;
    if (!path) return AUDIO_ERR_NOT_FOUND;
    if (!audio_out_ext_supported(path)) return AUDIO_ERR_FORMAT;
    FILE *next = fopen(path, "rb");
    if (!next) return AUDIO_ERR_NOT_FOUND;
    unsigned hz = 0, ch = 0; uint32_t off = 0, bytes = 0;
    if (!pcm_wav_parse(next, &hz, &ch, &off, &bytes)) { fclose(next); return AUDIO_ERR_FORMAT; }
    audio_out_stop();
    xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY);
    if (board_audio_open(false, hz, 1) != ESP_OK) {
        xSemaphoreGive(s_audio_out_ctx.lock); fclose(next); return AUDIO_ERR_INIT;
    }
    s_audio_out_ctx.owns_codec = true;
    if (board_audio_volume(s_audio_out_ctx.volume) != ESP_OK) {
        close_locked(); xSemaphoreGive(s_audio_out_ctx.lock); fclose(next); return AUDIO_ERR_INIT;
    }
    s_audio_out_ctx.file = next; s_audio_out_ctx.rate = hz; s_audio_out_ctx.channels = ch; s_audio_out_ctx.data_offset = off; s_audio_out_ctx.data_bytes = bytes; s_audio_out_ctx.consumed = 0;
    atomic_store(&s_audio_out_ctx.duration_ms, (uint64_t)bytes * 1000 / (hz * ch * 2));
    if (duration) *duration = atomic_load(&s_audio_out_ctx.duration_ms);
    board_audio_set_amplifier(true); s_audio_out_ctx.playing = true;
    xSemaphoreGive(s_audio_out_ctx.lock);
    xTaskNotifyGive(s_audio_out_ctx.worker);
    return AUDIO_OK;
}
void audio_out_pause(void)
{
    if (!s_audio_out_ctx.lock) return;
    xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY); s_audio_out_ctx.playing = false;
    if (s_audio_out_ctx.owns_codec) { board_audio_close(); s_audio_out_ctx.owns_codec = false; }
    xSemaphoreGive(s_audio_out_ctx.lock);
}
void audio_out_resume(void)
{
    if (!s_audio_out_ctx.lock) return;
    xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY);
    if (s_audio_out_ctx.file && !s_audio_out_ctx.playing) {
        if (!s_audio_out_ctx.owns_codec) {
            s_audio_out_ctx.owns_codec = board_audio_open(false, s_audio_out_ctx.rate, 1) == ESP_OK;
        }
        if (s_audio_out_ctx.owns_codec && board_audio_volume(s_audio_out_ctx.volume) == ESP_OK) {
            board_audio_set_amplifier(true); s_audio_out_ctx.playing = true;
        } else {
            s_audio_out_ctx.pending_error = AUDIO_ERR_INIT; close_locked();
        }
    }
    xSemaphoreGive(s_audio_out_ctx.lock);
    xTaskNotifyGive(s_audio_out_ctx.worker);
}
void audio_out_seek(uint32_t ms)
{
    if (!s_audio_out_ctx.lock) return;
    xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY);
    if (s_audio_out_ctx.file) {
        uint64_t frame = (uint64_t)ms * s_audio_out_ctx.rate / 1000;
        uint64_t bytes = frame * s_audio_out_ctx.channels * 2;
        if (bytes > s_audio_out_ctx.data_bytes) bytes = s_audio_out_ctx.data_bytes;
        if (!fseek(s_audio_out_ctx.file, s_audio_out_ctx.data_offset + (long)bytes, SEEK_SET)) {
            s_audio_out_ctx.consumed = bytes;
            atomic_store(&s_audio_out_ctx.position_ms, (uint64_t)s_audio_out_ctx.consumed * 1000 / (s_audio_out_ctx.rate * s_audio_out_ctx.channels * 2));
        } else { s_audio_out_ctx.pending_error = AUDIO_ERR_IO; close_locked(); }
    }
    xSemaphoreGive(s_audio_out_ctx.lock);
}
uint32_t audio_out_position_ms(void) { return atomic_load(&s_audio_out_ctx.position_ms); }
uint32_t audio_out_duration_ms(void) { return atomic_load(&s_audio_out_ctx.duration_ms); }
bool audio_out_is_playing(void) { return atomic_load(&s_audio_out_ctx.playing); }
void audio_out_set_volume(uint8_t v)
{
    s_audio_out_ctx.volume = v > 100 ? 100 : v;
    if (!s_audio_out_ctx.lock) return;
    xSemaphoreTake(s_audio_out_ctx.lock, portMAX_DELAY);
    if (s_audio_out_ctx.owns_codec) board_audio_volume(s_audio_out_ctx.volume);
    xSemaphoreGive(s_audio_out_ctx.lock);
}
uint8_t audio_out_volume(void) { return s_audio_out_ctx.volume; }
void audio_out_mock_inject(audio_err_t err) { (void)err; }
void audio_out_mock_set_available(bool value) { (void)value; }
