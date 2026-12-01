#include "lockscreen.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "lvgl.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "lv_theme_hardcore.h"
#include "app_storage.h"
#include "display_control.h"
#include "touch_control.h"
#include "wake_key.h"
#include "deepstoa_wake.h"
#include "sd_access_guard.h"
#include "image_loader.h"
#include "time_service.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#define MAX_IMAGES 256
#define NAME_BYTES 256
#define PATH_BYTES 520
typedef struct {
    uint32_t generation;
    unsigned width, height;
    bool random;
    char folder[256], previous[NAME_BYTES];
} image_request_t;
typedef struct {
    uint32_t generation;
    uint8_t *pixels;
    unsigned width, height;
    char name[NAME_BYTES], error[128];
} image_result_t;

static const char *TAG = "lockscreen";
typedef struct {
    wallpaper_preferences_t config;
    int idle_minutes;
    uint32_t interval_ms, generation;
    int64_t due;
    bool ready, busy, requested, wake;
    QueueHandle_t requests, results;
    lv_obj_t *overlay, *image, *label;
    lv_image_dsc_t descriptor;
    char previous[NAME_BYTES], clock[64];
} lockscreen_ctx_t;

static lockscreen_ctx_t s_lockscreen_ctx = {
    .idle_minutes = 15,
    .interval_ms = 300000,
};

static bool is_image(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".png") || !strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg"));
}
static int compare_names(const void *a, const void *b) { return strcmp(a, b); }

/* Every file operation and decoder call lives here, never in a LVGL callback. */
static void load_image(const image_request_t *request, image_result_t *result)
{
    result->generation = request->generation;
    result->width = request->width;
    result->height = request->height;
    char (*names)[NAME_BYTES] = heap_caps_calloc(MAX_IMAGES, NAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!names) { snprintf(result->error, sizeof(result->error), "Not enough image memory"); return; }
    DIR *dir = opendir(request->folder);
    if (!dir) {
        snprintf(result->error, sizeof(result->error), "Image folder unavailable");
        free(names); return;
    }
    unsigned count = 0;
    struct dirent *entry;
    char path[PATH_BYTES];
    while (count < MAX_IMAGES && (entry = readdir(dir))) {
        if (entry->d_name[0] == '.' || !is_image(entry->d_name) || strlen(entry->d_name) >= NAME_BYTES) continue;
        int length = snprintf(path, sizeof(path), "%s/%s", request->folder, entry->d_name);
        struct stat st;
        if (length < 0 || length >= sizeof(path) || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        strcpy(names[count++], entry->d_name);
    }
    closedir(dir);
    if (!count) {
        snprintf(result->error, sizeof(result->error), "No PNG or JPEG images in this folder");
        free(names); return;
    }
    qsort(names, count, NAME_BYTES, compare_names);
    unsigned start = 0;
    if (request->random) {
        /* Shuffle once; try each candidate at most once if some are invalid. */
        for (unsigned i = count; i > 1; --i) {
            unsigned j = esp_random() % i;
            char tmp[NAME_BYTES];
            memcpy(tmp, names[i - 1], NAME_BYTES);
            memcpy(names[i - 1], names[j], NAME_BYTES);
            memcpy(names[j], tmp, NAME_BYTES);
        }
        if (count > 1 && !strcmp(names[0], request->previous)) {
            char tmp[NAME_BYTES];
            memcpy(tmp, names[0], NAME_BYTES); memcpy(names[0], names[1], NAME_BYTES);
            memcpy(names[1], tmp, NAME_BYTES);
        }
    } else if (request->previous[0]) {
        while (start < count && strcmp(names[start], request->previous) <= 0) ++start;
        if (start == count) start = 0;
    }
    size_t bytes = (size_t)request->width * request->height;
    result->pixels = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!result->pixels) { snprintf(result->error, sizeof(result->error), "Not enough image memory"); free(names); return; }
    for (unsigned i = 0; i < count && !sd_access_guard_is_blocked(); ++i) {
        unsigned index = (start + i) % count;
        snprintf(path, sizeof(path), "%s/%s", request->folder, names[index]);
        image_loader_info_t info = {0};
        char error[128];
        image_loader_result_t code = image_loader_load_luma(path, request->width, request->height,
            result->pixels, bytes, &info, error, sizeof(error));
        if (code == IMAGE_LOADER_OK) {
            /* Ordered dithering preserves photo detail on the monochrome panel. */
            static const uint8_t bayer[4][4] = {{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
            for (unsigned y = 0; y < request->height; ++y)
                for (unsigned x = 0; x < request->width; ++x) {
                    size_t offset = (size_t)y * request->width + x;
                    result->pixels[offset] = result->pixels[offset] < 16 * bayer[y & 3][x & 3] + 8 ? 0 : 255;
                }
            strcpy(result->name, names[index]);
            ESP_LOGI(TAG, "Loaded %s (%ux%u)", path, info.width, info.height);
            free(names); return;
        }
        ESP_LOGW(TAG, "Skip %s: %s (%ux%u)", path, error, info.width, info.height);
        vTaskDelay(1);
    }
    free(result->pixels); result->pixels = NULL;
    snprintf(result->error, sizeof(result->error), "No usable images. Expected %u x %u PNG/JPEG.", request->width, request->height);
    free(names);
}
static void image_worker(void *unused)
{
    (void)unused;
    image_request_t request;
    while (xQueueReceive(s_lockscreen_ctx.requests, &request, portMAX_DELAY) == pdTRUE) {
        image_result_t result = {0};
        load_image(&request, &result);
        /* One outstanding job. Ownership transfers to the UI on receive. */
        xQueueSend(s_lockscreen_ctx.results, &result, portMAX_DELAY);
    }
    vTaskDelete(NULL);
}
static bool start_worker(void)
{
    if (s_lockscreen_ctx.requests) return true;
    s_lockscreen_ctx.requests = xQueueCreate(1, sizeof(image_request_t));
    s_lockscreen_ctx.results = xQueueCreate(1, sizeof(image_result_t));
    /* Decode below the main/UI task priority, including single-core builds. */
    if (s_lockscreen_ctx.requests && s_lockscreen_ctx.results && xTaskCreate(image_worker, "wallpaper", 12288, NULL, tskIDLE_PRIORITY, NULL) == pdPASS) return true;
    if (s_lockscreen_ctx.requests) vQueueDelete(s_lockscreen_ctx.requests);
    if (s_lockscreen_ctx.results) vQueueDelete(s_lockscreen_ctx.results);
    s_lockscreen_ctx.requests = s_lockscreen_ctx.results = NULL;
    return false;
}
static void clear_image(void)
{
    if (s_lockscreen_ctx.image) { lv_obj_delete(s_lockscreen_ctx.image); s_lockscreen_ctx.image = NULL; }
    lv_image_cache_drop(&s_lockscreen_ctx.descriptor);
    free((void *)s_lockscreen_ctx.descriptor.data);
    memset(&s_lockscreen_ctx.descriptor, 0, sizeof(s_lockscreen_ctx.descriptor));
}
static void message(const char *text)
{
    lv_label_set_text_fmt(s_lockscreen_ctx.label, "%s\n\n%s", text, DEEPSTOA_WAKE_KEY_HINT);
    lv_obj_center(s_lockscreen_ctx.label);
    lv_obj_remove_flag(s_lockscreen_ctx.label, LV_OBJ_FLAG_HIDDEN);
}
static void hide(void)
{
    if (!s_lockscreen_ctx.overlay) return;
    esp_err_t err = touch_control_set_power(true);
    if (err != ESP_OK && touch_indev) {
        ESP_LOGE(TAG, "Unlock aborted: touch restore failed: %s", esp_err_to_name(err));
        return;
    }
    wake_key_arm(false);
    ++s_lockscreen_ctx.generation; /* Invalidate a worker result arriving after wake. */
    clear_image();
    lv_obj_delete(s_lockscreen_ctx.overlay); s_lockscreen_ctx.overlay = s_lockscreen_ctx.label = NULL;
    epd_display_scene_changed();
    epd_display_request_clean();
    lv_display_trigger_activity(NULL);
    ESP_LOGI(TAG, "Unlocked");
}
static void clock_text(void)
{
    char text[64];
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(text, sizeof(text), time_service_get_format_24h() ? "%H:%M\n%Y-%m-%d" : "%I:%M %p\n%Y-%m-%d", &local);
    if (strcmp(text, s_lockscreen_ctx.clock)) { strcpy(s_lockscreen_ctx.clock, text); message(text); }
}
static void request_image(void)
{
    if (s_lockscreen_ctx.busy || sd_access_guard_is_blocked()) return;
    if (!start_worker()) {
        message("Image loader unavailable");
        s_lockscreen_ctx.due = esp_timer_get_time() + (int64_t)s_lockscreen_ctx.interval_ms * 1000;
        return;
    }
    image_request_t request = {
        .generation = s_lockscreen_ctx.generation,
        .width = epd_display_control_get_horizontal_resolution(),
        .height = epd_display_control_get_vertical_resolution(),
        .random = !strcmp(s_lockscreen_ctx.config.order, "Random"),
    };
    snprintf(request.folder, sizeof(request.folder), "%s", s_lockscreen_ctx.config.wallpaper_folder);
    snprintf(request.previous, sizeof(request.previous), "%s", s_lockscreen_ctx.previous);
    s_lockscreen_ctx.busy = xQueueSend(s_lockscreen_ctx.requests, &request, 0) == pdTRUE;
}
static void show(void)
{
    if (s_lockscreen_ctx.overlay || sd_access_guard_is_blocked()) return;
    ++s_lockscreen_ctx.generation; s_lockscreen_ctx.previous[0] = s_lockscreen_ctx.clock[0] = 0;
    epd_display_scene_changed();
    s_lockscreen_ctx.overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_lockscreen_ctx.overlay);
    lv_obj_set_size(s_lockscreen_ctx.overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_lockscreen_ctx.overlay, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_lockscreen_ctx.overlay, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_lockscreen_ctx.overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_lockscreen_ctx.overlay, LV_OBJ_FLAG_SCROLLABLE);
    s_lockscreen_ctx.label = lv_label_create(s_lockscreen_ctx.overlay);
    lv_obj_set_width(s_lockscreen_ctx.label, LV_PCT(90));
    lv_obj_set_style_text_align(s_lockscreen_ctx.label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_lockscreen_ctx.label, lv_color_black(), 0);
    lv_obj_set_style_text_font(s_lockscreen_ctx.label, LV_FONT_NORMAL, 0);
    if (!strcmp(s_lockscreen_ctx.config.lock_screen_type, "Slideshow")) {
        message("Loading wallpaper...");
        s_lockscreen_ctx.due = 0;
    } else if (!strcmp(s_lockscreen_ctx.config.lock_screen_type, "Datetime")) clock_text();
    else message("DeepStoa");
    /* Stop input immediately; wallpaper/clock updates never resume touch. */
    touch_control_set_power(false);
    wake_key_arm(true);
    epd_display_request_clean();
    ESP_LOGI(TAG, "Locked: %s", s_lockscreen_ctx.config.lock_screen_type);
}
void lockscreen_set_idle_minutes(int minutes)
{
    s_lockscreen_ctx.idle_minutes = minutes >= 0 && minutes <= 1440 ? minutes : 15;
}
void lockscreen_set_preferences(const wallpaper_preferences_t *preferences)
{
    if (!preferences) return;
    wallpaper_preferences_t config = *preferences;
    config.lock_screen_type[15] = config.frequency[15] = config.order[15] = 0;
    config.wallpaper_folder[255] = 0;
    if (!config.wallpaper_folder[0]) strcpy(config.wallpaper_folder, "/sdcard/.deepstoa/wallpaper/images");
    if (!memcmp(&config, &s_lockscreen_ctx.config, sizeof(config))) return;
    bool visible = s_lockscreen_ctx.overlay != NULL;
    hide(); s_lockscreen_ctx.config = config;
    s_lockscreen_ctx.interval_ms = !strcmp(config.frequency, "25 minutes") ? 1500000 :
        !strcmp(config.frequency, "60 minutes") ? 3600000 :
        !strcmp(config.frequency, "24 hours") ? 86400000 : 300000;
    if (visible) show();
}
static void restore_config(void)
{
    wallpaper_preferences_t config = {0};
    struct fdb_blob blob;
    fdb_blob_make(&blob, &config, sizeof(config));
    if (app_storage_get_blob("settings", "cfg_wp", &blob) != sizeof(config)) {
        strcpy(config.lock_screen_type, "Default"); strcpy(config.frequency, "5 minutes"); strcpy(config.order, "Random");
    }
    struct { int percentage, auto_sleep_minutes; } battery = {1, 15};
    fdb_blob_make(&blob, &battery, sizeof(battery));
    app_storage_get_blob("settings", "cfg_bat", &blob);
    lockscreen_set_idle_minutes(battery.auto_sleep_minutes);
    lockscreen_set_preferences(&config);
}
static bool can_present(const image_result_t *result)
{
    return s_lockscreen_ctx.overlay && !s_lockscreen_ctx.wake && !sd_access_guard_is_blocked() && !touch_control_is_modal() && result->generation == s_lockscreen_ctx.generation &&
        result->width == epd_display_control_get_horizontal_resolution() &&
        result->height == epd_display_control_get_vertical_resolution();
}
static void tick(lv_timer_t *timer)
{
    (void)timer;
    if (wake_key_take_press()) s_lockscreen_ctx.wake = true;
    if (s_lockscreen_ctx.results) {
        image_result_t result;
        if (xQueueReceive(s_lockscreen_ctx.results, &result, 0) == pdTRUE) {
            s_lockscreen_ctx.busy = false;
            if (can_present(&result)) {
                if (result.pixels) {
                    clear_image();
                    s_lockscreen_ctx.descriptor = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC,
                        .cf = LV_COLOR_FORMAT_L8, .w = result.width, .h = result.height, .stride = result.width},
                        .data_size = result.width * result.height, .data = result.pixels};
                    result.pixels = NULL;
                    s_lockscreen_ctx.image = lv_image_create(s_lockscreen_ctx.overlay);
                    lv_obj_remove_flag(s_lockscreen_ctx.image, LV_OBJ_FLAG_CLICKABLE);
                    lv_image_set_src(s_lockscreen_ctx.image, &s_lockscreen_ctx.descriptor);
                    lv_obj_center(s_lockscreen_ctx.image);
                    lv_obj_add_flag(s_lockscreen_ctx.label, LV_OBJ_FLAG_HIDDEN);
                    strcpy(s_lockscreen_ctx.previous, result.name);
                    epd_display_request_clean();
                } else if (!s_lockscreen_ctx.image) message(result.error);
                s_lockscreen_ctx.due = esp_timer_get_time() + (int64_t)s_lockscreen_ctx.interval_ms * 1000;
            }
            free(result.pixels);
        }
    }
    if (s_lockscreen_ctx.wake) {
        hide(); s_lockscreen_ctx.wake = s_lockscreen_ctx.requested = false; return;
    }
    /* Notifications/export may cover the wallpaper but never unlock it. */
    if (sd_access_guard_is_blocked() || touch_control_is_modal()) { s_lockscreen_ctx.requested = false; return; }
    if (!s_lockscreen_ctx.overlay) {
        bool idle = s_lockscreen_ctx.idle_minutes > 0 && lv_display_get_inactive_time(NULL) >= (uint32_t)s_lockscreen_ctx.idle_minutes * 60000;
        if ((s_lockscreen_ctx.requested || idle) && (!touch_indev || lv_indev_get_state(touch_indev) != LV_INDEV_STATE_PRESSED)) {
            s_lockscreen_ctx.requested = false; show();
        }
    }
    if (!s_lockscreen_ctx.overlay) return;
    if (!strcmp(s_lockscreen_ctx.config.lock_screen_type, "Datetime")) clock_text();
    else if (!strcmp(s_lockscreen_ctx.config.lock_screen_type, "Slideshow") && esp_timer_get_time() >= s_lockscreen_ctx.due) request_image();
}
esp_err_t lockscreen_init(void)
{
    if (s_lockscreen_ctx.ready) return ESP_OK;
    esp_err_t err = wake_key_init();
    if (err != ESP_OK) return err;
    restore_config();
    if (!lv_timer_create(tick, 100, NULL)) return ESP_ERR_NO_MEM;
    s_lockscreen_ctx.ready = true;
    ESP_LOGI(TAG, "Ready: idle=%d min, interval=%lu ms", s_lockscreen_ctx.idle_minutes, (unsigned long)s_lockscreen_ctx.interval_ms);
    return ESP_OK;
}
void lockscreen_show(void) { if (s_lockscreen_ctx.ready && !sd_access_guard_is_blocked()) s_lockscreen_ctx.requested = true; }
bool lockscreen_is_visible(void) { return s_lockscreen_ctx.overlay != NULL; }
