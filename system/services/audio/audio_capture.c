// Compatibility adapter for existing audio/chat service consumers.
// Hardware and AEC session ownership live in the controller.
#include "audio_capture.h"
#include "voice_recording.h"
#include "lvgl.h"

typedef struct {
    lv_timer_t *drain;
    bool cancelling;
} audio_capture_ctx_t;

static audio_capture_ctx_t s_audio_capture_ctx;

static void drain_cancelled(lv_timer_t *timer)
{
    if (!voice_recording_done()) return;
    voice_recording_release();
    s_audio_capture_ctx.cancelling = false;
    lv_timer_pause(timer);
}

esp_err_t audio_capture_init(void)
{
    if (s_audio_capture_ctx.drain) return ESP_OK;
    s_audio_capture_ctx.drain = lv_timer_create(drain_cancelled, 50, NULL);
    if (!s_audio_capture_ctx.drain) return ESP_ERR_NO_MEM;
    lv_timer_pause(s_audio_capture_ctx.drain);
    return ESP_OK;
}

void audio_capture_cancel(void)
{
    if (!voice_recording_is_active()) return;
    voice_recording_stop();
    s_audio_capture_ctx.cancelling = true;
    lv_timer_resume(s_audio_capture_ctx.drain);
}

bool audio_capture_prepare_shutdown(void)
{
    if (!voice_recording_is_active()) return true;
    voice_recording_stop();
    if (!voice_recording_done()) return false;
    voice_recording_release();
    s_audio_capture_ctx.cancelling = false;
    if (s_audio_capture_ctx.drain) lv_timer_pause(s_audio_capture_ctx.drain);
    return true;
}

esp_err_t audio_capture_start(void)
{
    if (audio_capture_init() != ESP_OK) return ESP_ERR_NO_MEM;
    if (s_audio_capture_ctx.cancelling) return ESP_ERR_INVALID_STATE;
    return voice_recording_start();
}
void audio_capture_stop(void) { voice_recording_stop(); }
bool audio_capture_done(void) { return voice_recording_done(); }
const int16_t *audio_capture_pcm(size_t *samples) { return voice_recording_pcm(samples); }
uint32_t audio_capture_elapsed_ms(void) { return voice_recording_elapsed_ms(); }
uint8_t audio_capture_level(void) { return voice_recording_level(); }
esp_err_t audio_capture_result(void) { return voice_recording_result(); }
void audio_capture_release(void) { voice_recording_release(); }
