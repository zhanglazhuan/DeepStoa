#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* LVGL ARGB8888 is B,G,R,A in memory on ESP32-S3. Output is physical
 * column-major x * (height/8) + y/8, MSB first, matching the vendor driver.
 * All three output buffers need width * height / 8 bytes. */
bool png_pixels_to_epd(const uint8_t *bgra, unsigned width, unsigned height,
                       size_t stride, uint8_t *mono, uint8_t *gray0,
                       uint8_t *gray1, size_t plane_bytes);

/* Device-side image loader produces packed 8-bit luminance. */
bool png_luma_to_epd(const uint8_t *luma, unsigned width, unsigned height,
                    uint8_t *mono, uint8_t *gray0, uint8_t *gray1, size_t plane_bytes);
