#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    IMAGE_LOADER_OK, IMAGE_LOADER_IO, IMAGE_LOADER_FORMAT,
    IMAGE_LOADER_SIZE, IMAGE_LOADER_LIMIT, IMAGE_LOADER_DECODE,
    IMAGE_LOADER_NO_MEMORY
} image_loader_result_t;
typedef enum { IMAGE_LOADER_UNKNOWN, IMAGE_LOADER_PNG, IMAGE_LOADER_JPEG } image_loader_format_t;
typedef struct {
    unsigned width, height;
    image_loader_format_t format;
    size_t file_bytes;
} image_loader_info_t;

/* Synchronous SD/stdio file loader, intended for a worker task. Reads the
 * encoded file into memory, checks its actual format and dimensions, then
 * decodes the complete image. NO resizing. PNG alpha composites over white.
 * On OK, output is packed 8-bit luminance, expected_width*expected_height.
 * Output is valid only on OK. All allocations are freed before returning.
 * Limits: file <=4 MiB, each axis <=800, each decoder allocation <=4 MiB.
 * PNG and 8-bit baseline/progressive JPEG only; no APNG, EXIF rotation or ICC
 * color management. JPEG variants unsupported by the decoder return DECODE.
 * info/error are optional; actual dimensions are reported on SIZE errors.
 */
image_loader_result_t image_loader_load_luma(const char *path,
    unsigned expected_width, unsigned expected_height, uint8_t *output,
    size_t output_bytes, image_loader_info_t *info, char *error, size_t error_bytes);

#ifdef __cplusplus
}
#endif
