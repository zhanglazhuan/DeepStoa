#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/sdmmc_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "aw9523.h"
#include "deepstoa_v1.h"
#include "epd_display.h"
#include "image_loader.h"
#include "png_to_epd.h"

#ifndef CONFIG_T_SHOW_PNG_REPEAT
#define CONFIG_T_SHOW_PNG_REPEAT 0
#endif
#define MAX_IMAGES 128
#define PATH_BYTES 512
#define CANVAS_BYTES ((size_t)EPD_WIDTH*EPD_HEIGHT)

static const char *TAG="t_show_png";
typedef char image_path_t[PATH_BYTES];

static esp_err_t mount_sd(sdmmc_card_t **card)
{
    sdmmc_host_t host=SDMMC_HOST_DEFAULT();
    host.flags=SDMMC_HOST_FLAG_4BIT;
    sdmmc_slot_config_t slot=SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk=DEEPV1_PIN_SD_CLK; slot.cmd=DEEPV1_PIN_SD_CMD;
    slot.d0=DEEPV1_PIN_SD_DAT0; slot.d1=DEEPV1_PIN_SD_DAT1;
    slot.d2=DEEPV1_PIN_SD_DAT2; slot.d3=DEEPV1_PIN_SD_DAT3; slot.width=4;
    const esp_vfs_fat_mount_config_t cfg={.format_if_mount_failed=false,
        .max_files=5,.allocation_unit_size=16*1024};
    return esp_vfs_fat_sdmmc_mount("/sdcard",&host,&slot,&cfg,card);
}

static int path_compare(const void *a,const void *b) { return strcmp(a,b); }

static unsigned find_images(image_path_t *paths)
{
    const char *folder=CONFIG_T_SHOW_PNG_DIRECTORY;
    DIR *dir=opendir(folder);
    if (!dir) {
        ESP_LOGE(TAG,"Cannot open %s; copy 480x800 PNG/JPEG files here on the SD card",folder);
        return 0;
    }
    unsigned count=0;
    struct dirent *entry;
    while ((entry=readdir(dir))) {
        const char *ext=strrchr(entry->d_name,'.');
        if (entry->d_name[0]=='.' || !ext ||
            (strcasecmp(ext,".png") && strcasecmp(ext,".jpg") && strcasecmp(ext,".jpeg"))) continue;
        char path[PATH_BYTES];
        int n=snprintf(path,sizeof(path),"%s/%s",folder,entry->d_name);
        if (n<0 || (size_t)n>=sizeof(path)) { ESP_LOGW(TAG,"Skip path too long"); continue; }
        struct stat st;
        if (stat(path,&st) || !S_ISREG(st.st_mode)) continue;
        if (count==MAX_IMAGES) { ESP_LOGW(TAG,"Image limit reached (%u)",MAX_IMAGES); break; }
        memcpy(paths[count++],path,(size_t)n+1);
    }
    closedir(dir);
    qsort(paths,count,sizeof(*paths),path_compare);
    return count;
}

static bool decode_image(const char *path, uint8_t *canvas, uint8_t *planes)
{
    image_loader_info_t info;
    char error[128];
    int64_t started=esp_timer_get_time();
    image_loader_result_t result=image_loader_load_luma(path,EPD_WIDTH,EPD_HEIGHT,
        canvas,CANVAS_BYTES,&info,error,sizeof(error));
    if (result!=IMAGE_LOADER_OK) {
        ESP_LOGW(TAG,"SKIP %s (%ux%u): code=%d %s",path,info.width,info.height,result,error);
        vTaskDelay(1); return false;
    }
    int64_t decoded=esp_timer_get_time();
    bool ok=png_luma_to_epd(canvas,EPD_WIDTH,EPD_HEIGHT,planes,
        planes+EPD_ARRAY,planes+2*EPD_ARRAY,EPD_ARRAY);
    ESP_LOGI(TAG,"%s: %s SD=%u bytes, %ux%u; full-decode=%" PRId64 "ms convert=%" PRId64 "ms",
        path,info.format==IMAGE_LOADER_PNG?"PNG":"JPEG",(unsigned)info.file_bytes,info.width,info.height,
        (decoded-started)/1000,(esp_timer_get_time()-decoded)/1000);
    ESP_LOGI(TAG,"Canvas=%u bytes planes=%u; PSRAM free=%u",
        (unsigned)CANVAS_BYTES,3*EPD_ARRAY,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return ok;
}

static bool display_image(const char *name, bool gray, const uint8_t *planes)
{
    int64_t started=esp_timer_get_time();
    ESP_LOGI(TAG,"SHOW %s mode=%s",name,gray?"4-GRAY":"MONO (ordered dithering)");
    if (gray) EPD_HW_Init_4G(); else EPD_HW_Init();
    if (epd_get_error()!=ESP_OK) return false;
    if (gray) EPD_Update_4Gray_WithBuffers(planes+EPD_ARRAY,planes+2*EPD_ARRAY);
    else EPD_WhiteScreen_ALL(planes);
    if (epd_get_error()!=ESP_OK) return false;
    int64_t refreshed=esp_timer_get_time();
    EPD_DeepSleep();
    if (epd_get_error()!=ESP_OK) return false;
    ESP_LOGI(TAG,"PASS: %s %s; init+waveform=%" PRId64 "ms; panel asleep, holding %ds",
        name,gray?"4-GRAY":"MONO",(refreshed-started)/1000,CONFIG_T_SHOW_PNG_HOLD_SECONDS);
    vTaskDelay(pdMS_TO_TICKS(CONFIG_T_SHOW_PNG_HOLD_SECONDS*1000));
    return true;
}

void app_main(void)
{
    ESP_LOGI(TAG,"=== SD PNG/JPEG -> full decode -> %dx%d display; no resizing ===",EPD_WIDTH,EPD_HEIGHT);
    if (!esp_psram_is_initialized()) { ESP_LOGE(TAG,"PSRAM is required"); return; }
    sdmmc_card_t *card=NULL;
    esp_err_t error=mount_sd(&card);
    if (error!=ESP_OK) { ESP_LOGE(TAG,"SD mount failed: %s (no formatting)",esp_err_to_name(error)); return; }
    image_path_t *paths=calloc(MAX_IMAGES,sizeof(*paths));
    uint8_t *canvas=heap_caps_malloc(CANVAS_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    uint8_t *planes=heap_caps_malloc(3*EPD_ARRAY,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    unsigned shown=0, skipped=0;
    if (!paths || !canvas || !planes) { ESP_LOGE(TAG,"Image buffers unavailable"); goto done; }
    unsigned count=find_images(paths);
    ESP_LOGI(TAG,"%u PNG/JPEG files in %s; only %dx%d accepted",count,CONFIG_T_SHOW_PNG_DIRECTORY,EPD_WIDTH,EPD_HEIGHT);
    if (!count) goto done;
    error=epd_gpio_config();
    if (error!=ESP_OK) { ESP_LOGE(TAG,"Display init: %s",esp_err_to_name(error)); goto done; }
    do {
        unsigned this_pass=0;
        for (unsigned i=0;i<count;++i) {
            if (!decode_image(paths[i],canvas,planes)) { ++skipped; continue; }
            if (!display_image(paths[i],false,planes) || !display_image(paths[i],true,planes)) {
                ESP_LOGE(TAG,"Panel failed: %s; stopping",esp_err_to_name(epd_get_error()));
                aw9523_set_pin(DEEPV1_AW_PIN_EPD_RESET,0);
                aw9523_set_pin(DEEPV1_AW_PIN_EPD_POWER,0);
                goto done;
            }
            shown+=2; ++this_pass;
        }
        if (!this_pass) break;
    } while (CONFIG_T_SHOW_PNG_REPEAT);
done:
    free(paths); free(canvas); free(planes);
    esp_vfs_fat_sdcard_unmount("/sdcard",card);
    ESP_LOGI(TAG,"TEST DONE: %u presentations, %u skipped; last image retained. RESET to replay.",shown,skipped);
}
