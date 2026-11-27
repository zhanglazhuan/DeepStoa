# Driver migration map

Drivers are organized by hardware device or capability, never by application
name. `lxj_` is reserved for migrated applications under `apps/`.

| Reference component | Target driver ownership | Status |
| --- | --- | --- |
| `aw9523` | `drivers/aw9523` | Existing driver; compare before changing |
| `epaper_lib`, `epaper_port` | `drivers/gdem0397t81p` + display controller | Existing path; do not duplicate |
| `button_bsp` | `system/input` and touch driver | Existing input path |
| `esp_wifi_bsp` | `system/services/wifi` | Existing service |
| `sdcard_bsp` | `system/controller/sd_control` | Existing service |
| `pcf85063_bsp` | `drivers/pcf85063` + `system/services/time` | Register driver migrated; time policy unchanged |
| `i2c_bsp` | shared IDF I2C ownership | No standalone duplicate |
| `axpPower` | `drivers/axp2101` | Register driver migrated; power policy remains in system/services/battery |
| `qmi8658_bsp` | `drivers/qmi8658` | Device driver migrated; no runtime consumer enabled |
| `shtc3_bsp` | `drivers/shtc3` | Device driver migrated; no runtime consumer enabled |
| `es8311_bsp` | `drivers/es8311` | Control driver migrated; I2S/audio backend remains unchanged |

New driver code must have one owner for bus initialization and must be consumed
by a system service before it is enabled in the build.

## Voice recording ownership

`drivers/board_audio` owns the DeepStoa ES8311/ES7210 codecs and shared I2S
hardware. ES7210 register control uses the official `esp_codec_dev` component;
there is no second local ES7210 driver or I2C bus owner.

`system/controller/voice_recording.h` owns the recording session, FreeRTOS tasks,
AEC and PCM buffer. The name describes the start/stop/buffer lifecycle; a raw
microphone device driver would not own these responsibilities. Existing chat
callers retain the `system/services/audio/audio_capture.h` facade.

The configuration verified in `debug/t_microphone` is used here: 16 kHz,
16-bit mono output, MIC1 + MIC3 analog reference (`MR`), MIC3 PGA fixed at 24 dB,
FD_HIGH_PERF / filter length 4 / VERYAGGR NLP, with SE/BSS, NS, VAD, AGC and
WakeNet disabled. RX uses 12 x 256-frame DMA buffers; feed runs on core1 at
priority 6, fetch on core0 at priority 5. DMA overflow makes the recording result
an error. The separate microphone test retains its diagnostic music and raw/AEC
comparison; production recording does not automatically play test music.

Call `voice_recording_start()`, then `voice_recording_stop()` when finished;
poll `voice_recording_done()`, check `voice_recording_result()`, consume
`voice_recording_pcm(&samples)`, and finally `voice_recording_release()` even on
an asynchronous error. PCM belongs to the controller until release. A clip is
limited to 60 seconds (1,920,000 bytes in PSRAM). A second start is rejected until
release; stop is asynchronous so the producer and AFE output can drain safely.

For duplex playback use `voice_recording_write()` from a single worker owned by
that session, with writable 16 kHz / 16-bit mono buffers; set playback volume via
`voice_recording_volume()`. Stop/join the writer before stopping/releasing the
recording. First write enables the speaker; release disables it. The existing
WAV player still owns a separate exclusive session and is not automatically mixed
with recording; the chat adapter continues pausing it before capture.

## Current board note

The reference sensor bus uses GPIO17/18, while the current DeepStoa board
definition assigns GPIO41/42 to the FT6336 touch bus. The migrated device
drivers therefore remain attach-only libraries. Enabling them in a system
service requires a confirmed schematic/pin mapping and an explicit shared-bus
owner first.
