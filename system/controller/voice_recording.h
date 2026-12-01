#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define VOICE_RECORDING_SAMPLE_RATE 16000
#define VOICE_RECORDING_MAX_SECONDS 60

// One session owns board_audio exclusively until release. Lifecycle calls must
// be serialized on the system/UI thread. A competing player keeps its session;
// start returns ESP_ERR_INVALID_STATE instead of closing someone else's codecs.
// Output is AEC-cleaned 16 kHz / signed 16-bit / mono PCM in PSRAM, max 60 s.
esp_err_t voice_recording_start(void);
// Asynchronous: stop, poll done, consume PCM, then release (also after errors).
void voice_recording_stop(void);
bool voice_recording_done(void);
bool voice_recording_is_active(void);
// Pointer remains valid until release. NULL until done; samples counts int16_t.
const int16_t *voice_recording_pcm(size_t *samples);
uint32_t voice_recording_elapsed_ms(void);
uint8_t voice_recording_level(void);
// Check after done. Capture overflows are reported as an error, not a good clip.
esp_err_t voice_recording_result(void);
void voice_recording_release(void);

// Optional far-end playback owned by this recording session. Call write from a
// single worker (blocking I/O), with 16 kHz / signed 16-bit / mono PCM. The buffer
// must be writable: codec software volume can modify it. Stop/join this writer
// before stop/release; never open a second board_audio/audio_out session.
// The session starts with the speaker amplifier disabled; first write enables it.
esp_err_t voice_recording_write(int16_t *pcm, size_t samples);
esp_err_t voice_recording_volume(unsigned volume);
