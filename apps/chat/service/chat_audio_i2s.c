// LVGL-thread adapter for the system microphone/AEC service.
#include "chat_audio.h"
#include "audio_capture.h"
#include "audio_service.h"
#include "lvgl.h"
typedef struct {
    lv_timer_t *timer;
    bool active;
    chat_audio_done_cb_t pending;
    void *pending_user;
} chat_audio_ctx_t;

static chat_audio_ctx_t s_chat_audio_ctx;
static void poll(lv_timer_t *t)
{
    if (!s_chat_audio_ctx.active || !audio_capture_done()) return;
    // Keep a naturally completed clip until stop() supplies its callback.
    if (!s_chat_audio_ctx.pending) return;
    chat_audio_done_cb_t cb = s_chat_audio_ctx.pending;
    void *user = s_chat_audio_ctx.pending_user;
    s_chat_audio_ctx.pending = NULL;
    size_t samples = 0;
    const int16_t *pcm = audio_capture_pcm(&samples);
    chat_audio_clip_t clip = {.pcm = pcm, .len = samples * sizeof(int16_t),
        .duration_ms = audio_capture_elapsed_ms(), .peak_level = audio_capture_level()};
    chat_audio_err_t err = audio_capture_result() == ESP_OK ? CHAT_AUDIO_OK : CHAT_AUDIO_ERR_INIT;
    if (err == CHAT_AUDIO_OK && clip.duration_ms < CHAT_REC_MIN_MS) err = CHAT_AUDIO_ERR_TOO_SHORT;
    s_chat_audio_ctx.active = false;
    s_chat_audio_ctx.pending_user = NULL;
    lv_timer_pause(t);
    if (cb) cb(&clip, err, user);
    audio_capture_release();
}
esp_err_t chat_audio_init(void)
{
    if (audio_capture_init() != ESP_OK) return ESP_ERR_NO_MEM;
    if (!s_chat_audio_ctx.timer) s_chat_audio_ctx.timer = lv_timer_create(poll, 50, NULL);
    if (s_chat_audio_ctx.timer) lv_timer_pause(s_chat_audio_ctx.timer);
    return s_chat_audio_ctx.timer ? ESP_OK : ESP_ERR_NO_MEM;
}
void chat_audio_cancel(void)
{
    s_chat_audio_ctx.pending = NULL;
    if (s_chat_audio_ctx.active) { audio_capture_cancel(); s_chat_audio_ctx.active = false; }
    s_chat_audio_ctx.pending_user = NULL;
    if (s_chat_audio_ctx.timer) lv_timer_pause(s_chat_audio_ctx.timer);
}
void chat_audio_deinit(void)
{
    chat_audio_cancel();
    if (s_chat_audio_ctx.timer) { lv_timer_delete(s_chat_audio_ctx.timer); s_chat_audio_ctx.timer = NULL; }
}
bool chat_audio_is_available(void) { return s_chat_audio_ctx.timer != NULL; }
esp_err_t chat_audio_start(void)
{
    if (!s_chat_audio_ctx.timer || s_chat_audio_ctx.active) return ESP_ERR_INVALID_STATE;
    if (audio_service_state() == AUDIO_STATE_PLAYING) audio_service_toggle();
    esp_err_t err = audio_capture_start();
    if (err == ESP_OK) { s_chat_audio_ctx.active = true; s_chat_audio_ctx.pending = NULL; lv_timer_resume(s_chat_audio_ctx.timer); }
    return err;
}
esp_err_t chat_audio_stop(chat_audio_done_cb_t cb, void *user)
{
    if (!cb) return ESP_ERR_INVALID_ARG;
    if (!s_chat_audio_ctx.active) {
        chat_audio_clip_t clip = {0};
        cb(&clip, CHAT_AUDIO_ERR_TOO_SHORT, user);
        return ESP_OK;
    }
    s_chat_audio_ctx.pending = cb; s_chat_audio_ctx.pending_user = user; audio_capture_stop();
    return ESP_OK;
}
uint32_t chat_audio_elapsed_ms(void) { return s_chat_audio_ctx.active ? audio_capture_elapsed_ms() : 0; }
uint8_t chat_audio_level(void) { return s_chat_audio_ctx.active ? audio_capture_level() : 0; }
void chat_audio_mock_inject(chat_audio_err_t err) { (void)err; }
void chat_audio_mock_set_available(bool value) { (void)value; }
