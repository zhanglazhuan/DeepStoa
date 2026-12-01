#include "png_to_epd.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t pixels[8*40], mono[9], gray0[9], gray1[9];

static void solid(uint8_t value, uint8_t alpha)
{
    memset(pixels,0x5a,sizeof(pixels)); /* Row padding must not become pixels. */
    for(unsigned y=0;y<8;++y) for(unsigned x=0;x<8;++x) {
        uint8_t *p=pixels+y*40+x*4;
        p[0]=p[1]=p[2]=value; p[3]=alpha;
    }
}

static void convert(void)
{
    mono[8]=gray0[8]=gray1[8]=0xa5;
    assert(png_pixels_to_epd(pixels,8,8,40,mono,gray0,gray1,8));
    assert(mono[8]==0xa5 && gray0[8]==0xa5 && gray1[8]==0xa5);
}

int main(void)
{
    /* Known vendor gray encodings: black=11, dark=01, light=10, white=00. */
    const uint8_t first[]={0xff,0,0xff,0}, second[]={0xff,0xff,0,0};
    for(unsigned q=0;q<4;++q) {
        solid(q*85,255); convert();
        for(unsigned x=0;x<8;++x) assert(gray0[x]==first[q] && gray1[x]==second[q]);
    }
    solid(255,255); convert();
    for(unsigned x=0;x<8;++x) assert(mono[x]==0xff);
    solid(0,255); convert();
    for(unsigned x=0;x<8;++x) assert(mono[x]==0);
    solid(0,0); convert(); /* Transparent black must composite to white. */
    for(unsigned x=0;x<8;++x) assert(mono[x]==0xff && gray0[x]==0 && gray1[x]==0);

    solid(128,255); convert();
    unsigned white=0;
    for(unsigned x=0;x<8;++x) for(unsigned bit=0;bit<8;++bit) white+=(mono[x]>>bit)&1u;
    assert(white==32); /* Half-tone ordered dithering. */
    solid(255,255);
    uint8_t *p=pixels+3*40+2*4; p[0]=p[1]=p[2]=0;
    convert();
    for(unsigned x=0;x<8;++x) {
        assert(mono[x]==(x==2?0xef:0xff)); /* x=2,y=3 -> column 2, bit 4. */
        assert(gray0[x]==(x==2?0x10:0) && gray1[x]==(x==2?0x10:0));
    }
    /* Red and blue are not interchangeable in little-endian ARGB8888. */
    solid(0,255);
    for(unsigned y=0;y<8;++y) for(unsigned x=0;x<8;++x) pixels[y*40+x*4+2]=255;
    convert();
    for(unsigned x=0;x<8;++x) assert(gray0[x]==0 && gray1[x]==0xff);

    assert(!png_pixels_to_epd(NULL,8,8,40,mono,gray0,gray1,8));
    assert(!png_pixels_to_epd(pixels,8,7,40,mono,gray0,gray1,8));
    assert(!png_pixels_to_epd(pixels,8,8,31,mono,gray0,gray1,8));
    assert(!png_pixels_to_epd(pixels,8,8,40,mono,gray0,gray1,7));
    /* The SD path must produce exactly the same planes from L8. */
    uint8_t luma[64];
    for (unsigned q=0;q<4;++q) {
        memset(luma,q*85,sizeof(luma));
        assert(png_luma_to_epd(luma,8,8,mono,gray0,gray1,8));
        for(unsigned x=0;x<8;++x) assert(gray0[x]==first[q] && gray1[x]==second[q]);
    }
    memset(luma,255,sizeof(luma)); luma[3*8+2]=0;
    assert(png_luma_to_epd(luma,8,8,mono,gray0,gray1,8));
    assert(mono[2]==0xef && gray0[2]==0x10 && gray1[2]==0x10);
    assert(!png_luma_to_epd(luma,8,8,mono,gray0,gray1,7));
    puts("PASS: grayscale planes, BGRA order, alpha, dithering, column/MSB layout, stride and bounds");
}
