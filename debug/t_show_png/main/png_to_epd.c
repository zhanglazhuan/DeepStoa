#include "png_to_epd.h"
#include <string.h>

static bool convert(const uint8_t *pixels, bool is_bgra, unsigned width, unsigned height,
                       size_t stride, uint8_t *mono, uint8_t *gray0,
                       uint8_t *gray1, size_t plane_bytes)
{
    if (!pixels || !mono || !gray0 || !gray1 || !width || !height || height%8 ||
        stride/(is_bgra?4:1) < width ||
        height > SIZE_MAX/stride || width > SIZE_MAX/(height/8) ||
        plane_bytes < (size_t)width*(height/8)) return false;
    size_t bytes = (size_t)width*(height/8);
    memset(mono, 0xff, bytes);
    memset(gray0, 0, bytes);
    memset(gray1, 0, bytes);
    static const uint8_t bayer[4][4] = {
        {0,8,2,10}, {12,4,14,6}, {3,11,1,9}, {15,7,13,5}
    };
    for (unsigned y=0; y<height; ++y) {
        for (unsigned x=0; x<width; ++x) {
            const uint8_t *p = pixels + y*stride + (size_t)x*(is_bgra?4:1);
            unsigned luma = *p;
            if (is_bgra) {
                luma = (77u*p[2] + 150u*p[1] + 29u*p[0] + 128u)>>8;
                luma = (luma*p[3] + 255u*(255u-p[3]) + 127u)/255u;
            }
            size_t offset = (size_t)x*(height/8) + y/8;
            uint8_t mask = (uint8_t)(0x80u>>(y&7));
            if (luma < 16u*bayer[y&3][x&3]+8u) mono[offset] &= (uint8_t)~mask;
            unsigned level = (luma+42u)/85u; /* 0 black, 1 dark, 2 light, 3 white. */
            /* Match In2bytes_Out1byte_RAM1/RAM2 and their inversion in the
             * original vendor 4-gray routine: 0->11, 1->01, 2->10, 3->00. */
            if (!(level&1u)) gray0[offset] |= mask;
            if (!(level&2u)) gray1[offset] |= mask;
        }
    }
    return true;
}

bool png_pixels_to_epd(const uint8_t *bgra, unsigned width, unsigned height,
                       size_t stride, uint8_t *mono, uint8_t *gray0,
                       uint8_t *gray1, size_t plane_bytes)
{
    return convert(bgra,true,width,height,stride,mono,gray0,gray1,plane_bytes);
}

bool png_luma_to_epd(const uint8_t *luma, unsigned width, unsigned height,
                    uint8_t *mono, uint8_t *gray0, uint8_t *gray1, size_t plane_bytes)
{
    return convert(luma,false,width,height,width,mono,gray0,gray1,plane_bytes);
}
