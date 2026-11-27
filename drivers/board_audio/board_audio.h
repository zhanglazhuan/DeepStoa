#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// One owner at a time. Open/close on the system/UI thread; stop I/O tasks
// before closing. Capture uses the verified 16 kHz, four-slot ES7210 path.
esp_err_t board_audio_open(bool capture, unsigned rate, unsigned channels);
void board_audio_close(void);
esp_err_t board_audio_read(int16_t *raw, size_t frames);
// Call before capture workers start, after allocating AFE/buffers. Drops startup
// backlog and resets overflow diagnostics. No concurrent read is allowed.
esp_err_t board_audio_reset_capture(void);
uint32_t board_audio_rx_overflows(void);
esp_err_t board_audio_write(int16_t *pcm, size_t samples);
esp_err_t board_audio_volume(unsigned volume);
void board_audio_set_amplifier(bool enabled);
// Verified AEC input: MIC1 + analog playback reference MIC3 (slot0, slot1).
void board_audio_to_mr(const int16_t *raw, int16_t *mr, size_t frames);
