#include "wallpaper_samples.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define ROOT "/sdcard/.deepstoa/wallpaper/images"
static const char *TAG="sd_wallpaper";
extern const uint8_t image01_start[] asm("_binary_sd_wallpaper01_png_start");
extern const uint8_t image01_end[] asm("_binary_sd_wallpaper01_png_end");
extern const uint8_t image02_start[] asm("_binary_sd_wallpaper02_png_start");
extern const uint8_t image02_end[] asm("_binary_sd_wallpaper02_png_end");
extern const uint8_t image03_start[] asm("_binary_sd_wallpaper03_png_start");
extern const uint8_t image03_end[] asm("_binary_sd_wallpaper03_png_end");
typedef struct {const char *name; const uint8_t *begin,*end;} sample_t;
static const sample_t samples[]={
    {"sample_wallpaper01.png",image01_start,image01_end},
    {"sample_wallpaper02.png",image02_start,image02_end},
    {"sample_wallpaper03.png",image03_start,image03_end},
};

static bool ensure_dir(const char *path)
{
    struct stat st;
    bool ok=mkdir(path,0775)==0 || (errno==EEXIST && stat(path,&st)==0 && S_ISDIR(st.st_mode));
    if (!ok) ESP_LOGE(TAG,"Directory failed: %s errno=%d",path,errno);
    return ok;
}

static bool matches(const char *path,const sample_t *image)
{
    FILE *file=fopen(path,"rb");
    if (!file) {ESP_LOGE(TAG,"Verify open failed: %s errno=%d",path,errno); return false;}
    uint8_t buffer[1024]={0};
    bool ok=true;
    size_t size=(size_t)(image->end-image->begin);
    for (size_t offset=0;offset<size;) {
        size_t n=size-offset;
        if (n>sizeof(buffer)) n=sizeof(buffer);
        size_t read=fread(buffer,1,n,file);
        if (read!=n || memcmp(buffer,image->begin+offset,n)) {
            ESP_LOGE(TAG,"Verify mismatch: %s offset=%u read=%u expected=%u errno=%d",
                path,(unsigned)offset,(unsigned)read,(unsigned)n,errno);
            ESP_LOGE(TAG,"First bytes read=%02x %02x %02x %02x expected=%02x %02x %02x %02x",
                buffer[0],buffer[1],buffer[2],buffer[3],image->begin[offset],image->begin[offset+1],
                image->begin[offset+2],image->begin[offset+3]);
            ok=false; break;
        }
        offset+=n;
    }
    if (fgetc(file)!=EOF || ferror(file)) {ESP_LOGE(TAG,"Verify length/read error: %s",path); ok=false;}
    if (fclose(file)) {ESP_LOGE(TAG,"Verify close failed: %s errno=%d",path,errno); ok=false;}
    return ok;
}

bool seed_wallpaper_samples(void)
{
    if (!ensure_dir("/sdcard/.deepstoa") || !ensure_dir("/sdcard/.deepstoa/wallpaper") || !ensure_dir(ROOT))
        return false;
    unsigned verified=0;
    for (unsigned i=0;i<sizeof(samples)/sizeof(samples[0]);++i) {
        const sample_t *image=&samples[i];
        size_t size=(size_t)(image->end-image->begin);
        static const uint8_t header[]={137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R',0,0,1,224,0,0,3,32};
        if (size<33 || memcmp(image->begin,header,sizeof(header))) {
            ESP_LOGE(TAG,"Embedded sample must be a 480x800 PNG: %s",image->name); return false;
        }
        char path[160],temp[176];
        snprintf(path,sizeof(path),ROOT "/%s",image->name);
        struct stat st;
        if (stat(path,&st)==0) {
            if (!S_ISREG(st.st_mode) || !matches(path,image)) {
                ESP_LOGE(TAG,"KEEP existing different file: %s; not overwritten",path); return false;
            }
            ESP_LOGI(TAG,"KEEP + VERIFIED: %s (%u bytes)",path,(unsigned)size);
            ++verified; continue;
        }
        if (errno!=ENOENT) {ESP_LOGE(TAG,"Stat failed: %s errno=%d",path,errno); return false;}
        snprintf(temp,sizeof(temp),"%s.seed.tmp",path);
        int fd=open(temp,O_WRONLY|O_CREAT|O_EXCL,0664);
        if (fd<0) {ESP_LOGE(TAG,"Cannot create temporary file: %s",temp); return false;}
        FILE *file=fdopen(fd,"wb");
        if (!file) {ESP_LOGE(TAG,"fdopen failed: %s errno=%d",temp,errno); close(fd); unlink(temp); return false;}
        uint8_t *block=malloc(4096);
        if (!block) {fclose(file); unlink(temp); return false;}
        bool ok=true;
        for (size_t offset=0;offset<size;) {
            size_t n=size-offset;
            if (n>4096) n=4096;
            /* Give FATFS/SDMMC an internal RAM source, not mapped flash. */
            memcpy(block,image->begin+offset,n);
            if (fwrite(block,1,n,file)!=n) {
                ESP_LOGE(TAG,"Write failed: %s offset=%u errno=%d",temp,(unsigned)offset,errno);
                ok=false; break;
            }
            offset+=n;
            vTaskDelay(1);
        }
        free(block);
        if (fflush(file)) {ESP_LOGE(TAG,"Flush failed: %s errno=%d",temp,errno); ok=false;}
        if (fsync(fileno(file))) {ESP_LOGE(TAG,"Sync failed: %s errno=%d",temp,errno); ok=false;}
        if (fclose(file)) {ESP_LOGE(TAG,"Close failed: %s errno=%d",temp,errno); ok=false;}
        if (ok) ok=matches(temp,image);
        if (!ok) {unlink(temp); return false;}
        if (rename(temp,path)) {ESP_LOGE(TAG,"Rename failed: %s errno=%d",path,errno); unlink(temp); return false;}
        if (!matches(path,image)) return false;
        ++verified;
        ESP_LOGI(TAG,"CREATED + READBACK VERIFIED: %s (%u bytes, 480x800 PNG)",path,(unsigned)size);
    }
    ESP_LOGI(TAG,"PHYSICAL SD READY: %u/%u files verified in " ROOT,
        verified,(unsigned)(sizeof(samples)/sizeof(samples[0])));
    return true;
}
