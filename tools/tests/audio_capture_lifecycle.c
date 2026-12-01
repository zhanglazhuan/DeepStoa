#include <assert.h>
#include "lvgl.h"
#include "voice_recording.h"
#include "audio_capture.h"
#include "audio_service.h"
#include "chat_audio.h"

static bool active, finished, stop_requested;
static unsigned releases, callbacks;
static int16_t clip_samples[32];
esp_err_t voice_recording_start(void)
{
    if (active) return ESP_ERR_INVALID_STATE;
    active = true; finished = stop_requested = false;
    return ESP_OK;
}
void voice_recording_stop(void) { stop_requested = true; }
bool voice_recording_done(void) { return active && finished; }
bool voice_recording_is_active(void) { return active; }
const int16_t *voice_recording_pcm(size_t *samples) { *samples = 32; return clip_samples; }
uint32_t voice_recording_elapsed_ms(void) { return 500; }
uint8_t voice_recording_level(void) { return 50; }
esp_err_t voice_recording_result(void) { return ESP_OK; }
void voice_recording_release(void) { assert(active && finished); active = false; ++releases; }
audio_state_t audio_service_state(void) { return AUDIO_STATE_STOPPED; }
void audio_service_toggle(void) {}
static void step(void) { lv_tick_inc(60); lv_timer_handler(); }
static unsigned timers(void)
{
    unsigned count = 0;
    for (lv_timer_t *timer = lv_timer_get_next(NULL); timer; timer = lv_timer_get_next(timer)) ++count;
    return count;
}
static void completed(const chat_audio_clip_t *clip, chat_audio_err_t error, void *user)
{
    assert(clip->pcm == clip_samples && error == CHAT_AUDIO_OK && user == (void *)1);
    ++callbacks;
    chat_audio_deinit(); /* The adapter must survive its timer being deleted in this callback. */
}
void test_audio_capture_lifecycle(void)
{
    assert(audio_capture_prepare_shutdown());
    assert(audio_capture_init() == ESP_OK);
    unsigned baseline = timers();
    assert(chat_audio_init() == ESP_OK && timers() == baseline + 1);
    assert(chat_audio_start() == ESP_OK);
    chat_audio_deinit();
    assert(stop_requested && active && timers() == baseline);
    step(); assert(!releases); // No worker deletion or premature buffer release.
    finished = true; step();
    assert(releases == 1 && !active && !callbacks);
    assert(chat_audio_init() == ESP_OK && chat_audio_start() == ESP_OK);
    assert(chat_audio_stop(completed, (void *)1) == ESP_OK);
    finished = true; step();
    assert(callbacks == 1 && releases == 2 && timers() == baseline);
    assert(chat_audio_init() == ESP_OK && chat_audio_start() == ESP_OK);
    assert(!audio_capture_prepare_shutdown() && stop_requested);
    finished = true;
    assert(audio_capture_prepare_shutdown() && releases == 3);
    chat_audio_deinit();
    assert(timers() == baseline);
}
