#include "image_loader.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILE_BYTES (4u*1024u*1024u)
#define MAX_ALLOCATION_BYTES (4u*1024u*1024u)
#define MAX_AXIS 800u

static void *decoder_malloc(size_t bytes)
{
    return bytes<=MAX_ALLOCATION_BYTES?malloc(bytes):NULL;
}
static void *decoder_realloc(void *p,size_t bytes)
{
    return bytes<=MAX_ALLOCATION_BYTES?realloc(p,bytes):NULL;
}

/* Keep backend symbols private, independent of LVGL and the EPUB miniz copy.
 * Decoder reads from the complete encoded buffer; no streaming or scaling. */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_GIF
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS MAX_AXIS
#define STBI_MALLOC(sz) decoder_malloc(sz)
#define STBI_REALLOC(p,sz) decoder_realloc(p,sz)
#define STBI_FREE(p) free(p)
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "vendor/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}

static uint32_t crc32(const uint8_t *p,size_t bytes)
{
    static const uint32_t table[16]={0,0x1db71064,0x3b6e20c8,0x26d930ac,
        0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,0xedb88320,0xf00f9344,
        0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c};
    uint32_t crc=UINT32_MAX;
    while (bytes--) {
        crc^=*p++;
        crc=(crc>>4)^table[crc&15]; crc=(crc>>4)^table[crc&15];
    }
    return ~crc;
}

/* stb_image does not validate PNG chunk CRCs. Check structure, CRCs and the
 * single-frame contract before handing the encoded buffer to the decoder. */
static bool valid_png(const uint8_t *data,size_t bytes)
{
    size_t offset=8;
    bool header=false, palette=false, idat=false, after_idat=false;
    while (bytes-offset>=12) {
        const uint8_t *p=data+offset;
        uint32_t length=be32(p),type=be32(p+4);
        if (length>bytes-offset-12 || length>INT32_MAX) return false;
        bool ihdr=type==0x49484452, plte=type==0x504c5445;
        bool image_data=type==0x49444154, end=type==0x49454e44;
        for (unsigned i=4;i<8;++i)
            if (!((p[i]>='A'&&p[i]<='Z')||(p[i]>='a'&&p[i]<='z'))) return false;
        if ((p[6]&32) || (!header&&!ihdr) || (header&&ihdr)) return false;
        if (!(p[4]&32) && !(ihdr||plte||image_data||end)) return false;
        if (type==0x6163544c) return false; /* APNG acTL. */
        if ((ihdr&&length!=13) || (plte&&(palette||idat||!length||length%3||length>768)) ||
            (image_data&&after_idat) || (end&&(length||!idat))) return false;
        if (crc32(p+4,(size_t)length+4)!=be32(p+8+length)) return false;
        if (ihdr) header=true;
        if (plte) palette=true;
        if (idat&&!image_data) after_idat=true;
        if (image_data) idat=true;
        offset+=(size_t)length+12;
        if (end) return offset==bytes;
    }
    return false;
}

/* Read SOF metadata ourselves: the decoder's metadata API already applies its
 * maximum-axis limit and would hide the actual dimensions of oversized JPGs. */
static bool jpeg_dimensions(const uint8_t *data,size_t bytes,unsigned *width,unsigned *height)
{
    size_t offset=2;
    while (offset<bytes) {
        if (data[offset++]!=0xff) return false;
        while (offset<bytes && data[offset]==0xff) ++offset;
        if (offset==bytes) return false;
        uint8_t marker=data[offset++];
        if (!marker || marker==0xd8 || marker==0xd9 || marker==0xda) return false;
        if (marker==0x01 || (marker>=0xd0 && marker<=0xd7)) continue;
        if (bytes-offset<2) return false;
        unsigned length=((unsigned)data[offset]<<8)|data[offset+1];
        if (length<2 || length>bytes-offset) return false;
        if (marker>=0xc0 && marker<=0xcf && marker!=0xc4 && marker!=0xc8 && marker!=0xcc) {
            if (length<8) return false;
            *height=((unsigned)data[offset+3]<<8)|data[offset+4];
            *width=((unsigned)data[offset+5]<<8)|data[offset+6];
            return *width && *height;
        }
        offset+=length;
    }
    return false;
}

static image_loader_result_t failure(image_loader_result_t result,
    char *error,size_t bytes,const char *message)
{
    if (error&&bytes) snprintf(error,bytes,"%s",message?message:"Image decoding failed");
    return result;
}

image_loader_result_t image_loader_load_luma(const char *path,
    unsigned expected_width,unsigned expected_height,uint8_t *output,
    size_t output_bytes,image_loader_info_t *info,char *error,size_t error_bytes)
{
    image_loader_info_t details={0};
    if (info) *info=details;
    if (error&&error_bytes) error[0]=0;
    if (!path||!output||!expected_width||!expected_height||
        expected_width>MAX_AXIS||expected_height>MAX_AXIS||
        output_bytes<(size_t)expected_width*expected_height)
        return failure(IMAGE_LOADER_SIZE,error,error_bytes,"Invalid output canvas");
    FILE *file=fopen(path,"rb");
    if (!file) return failure(IMAGE_LOADER_IO,error,error_bytes,"Cannot open image");
    uint8_t *encoded=NULL, *rgba=NULL;
    image_loader_result_t result=IMAGE_LOADER_IO;
    if (fseek(file,0,SEEK_END)) goto cleanup;
    long file_bytes=ftell(file);
    if (file_bytes<0 || fseek(file,0,SEEK_SET)) goto cleanup;
    details.file_bytes=(size_t)file_bytes;
    if (!file_bytes || (unsigned long)file_bytes>MAX_FILE_BYTES) {
        result=failure(IMAGE_LOADER_LIMIT,error,error_bytes,"Image file must be 1 byte to 4 MiB"); goto cleanup;
    }
    encoded=malloc((size_t)file_bytes);
    if (!encoded) { result=failure(IMAGE_LOADER_NO_MEMORY,error,error_bytes,"Encoded image allocation failed"); goto cleanup; }
    if (fread(encoded,1,(size_t)file_bytes,file)!=(size_t)file_bytes || ferror(file)) goto cleanup;
    static const uint8_t png_signature[8]={137,80,78,71,13,10,26,10};
    if (file_bytes>=33 && !memcmp(encoded,png_signature,8)) details.format=IMAGE_LOADER_PNG;
    else if (file_bytes>=4 && encoded[0]==0xff && encoded[1]==0xd8) details.format=IMAGE_LOADER_JPEG;
    else { result=failure(IMAGE_LOADER_FORMAT,error,error_bytes,"Only PNG/JPEG image content is accepted"); goto cleanup; }
    int width=0,height=0,channels=0;
    if (details.format==IMAGE_LOADER_PNG) {
        /* Read actual IHDR dimensions before any pixel buffer allocation. */
        if (be32(encoded+8)!=13 || memcmp(encoded+12,"IHDR",4)) {
            result=failure(IMAGE_LOADER_FORMAT,error,error_bytes,"Invalid PNG header"); goto cleanup;
        }
        details.width=be32(encoded+16); details.height=be32(encoded+20);
    } else {
        if (!jpeg_dimensions(encoded,(size_t)file_bytes,&details.width,&details.height)) {
            result=failure(IMAGE_LOADER_FORMAT,error,error_bytes,"Invalid JPEG frame header"); goto cleanup;
        }
    }
    if (details.width!=expected_width || details.height!=expected_height) {
        result=failure(IMAGE_LOADER_SIZE,error,error_bytes,"Dimensions must match the display exactly; resizing disabled"); goto cleanup;
    }
    if ((details.format==IMAGE_LOADER_PNG && !valid_png(encoded,(size_t)file_bytes)) ||
        (details.format==IMAGE_LOADER_JPEG && (encoded[file_bytes-2]!=0xff || encoded[file_bytes-1]!=0xd9))) {
        result=failure(IMAGE_LOADER_FORMAT,error,error_bytes,"Invalid/truncated PNG or JPEG container"); goto cleanup;
    }
    rgba=stbi_load_from_memory(encoded,(int)file_bytes,&width,&height,&channels,4);
    if (!rgba) { result=failure(IMAGE_LOADER_DECODE,error,error_bytes,stbi_failure_reason()); goto cleanup; }
    if ((unsigned)width!=expected_width || (unsigned)height!=expected_height) {
        result=failure(IMAGE_LOADER_SIZE,error,error_bytes,"Decoder dimensions differ from header"); goto cleanup;
    }
    for (size_t i=0;i<(size_t)width*height;++i) {
        const uint8_t *p=rgba+i*4;
        unsigned luma=(77u*p[0]+150u*p[1]+29u*p[2]+128u)>>8;
        output[i]=(uint8_t)((luma*p[3]+255u*(255u-p[3])+127u)/255u);
    }
    result=IMAGE_LOADER_OK;
cleanup:
    free(encoded); stbi_image_free(rgba);
    if (fclose(file) && result==IMAGE_LOADER_OK) result=IMAGE_LOADER_IO;
    if (result==IMAGE_LOADER_IO) failure(result,error,error_bytes,"Image read/seek/close failed");
    if (info) *info=details;
    return result;
}
