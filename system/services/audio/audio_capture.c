// Compatibility adapter for existing audio/chat service consumers.
// Hardware and AEC session ownership live in the controller.
#include "audio_capture.h"
#include "voice_recording.h"

esp_err_t audio_capture_start(void) { return voice_recording_start(); }
void audio_capture_stop(void) { voice_recording_stop(); }
bool audio_capture_done(void) { return voice_recording_done(); }
const int16_t *audio_capture_pcm(size_t *samples) { return voice_recording_pcm(samples); }
uint32_t audio_capture_elapsed_ms(void) { return voice_recording_elapsed_ms(); }
uint8_t audio_capture_level(void) { return voice_recording_level(); }
esp_err_t audio_capture_result(void) { return voice_recording_result(); }
void audio_capture_release(void) { voice_recording_release(); }
