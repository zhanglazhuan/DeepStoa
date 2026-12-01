/* DeepStoa V1.1 SDMMC + FATFS hardware test.
 *
 * This is a standalone debug image.  It validates the actual board wiring
 * without changing the production application startup sequence.
 */

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <dirent.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/sdmmc_host.h"
#include "driver/gpio.h"
#include "sdmmc_cmd.h"

#include "deepstoa_v1.h"
#include "aw9523.h"
#ifdef CONFIG_T_SD_USB_MSC
#include "usb_sd.h"
#endif
#ifdef T_SD_WRITE_WALLPAPER
#include "wallpaper_samples.h"
#else
#include "anki_samples.h"
#endif

static const char *TAG = "t_sd";
#define MOUNT_POINT "/sdcard"
#define TEST_FILE   MOUNT_POINT "/deepstoa_sd_test.txt"
#define TEST_TEXT   "DeepStoa V1 SD test OK\n"

#ifndef T_SD_WRITE_WALLPAPER
static bool create_parent_dirs(char *path)
{
    for (char *p = path + strlen(MOUNT_POINT) + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        struct stat st;
        bool ok = mkdir(path, 0775) == 0 ||
            (errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode));
        *p = '/';
        if (!ok) return false;
    }
    return true;
}

static bool sample_matches(const char *path, size_t index)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = true;
    for (size_t j = 0; j < anki_samples[index].size; ++j) {
        if (fgetc(f) != anki_samples[index].data[j]) { ok = false; break; }
    }
    if (fgetc(f) != EOF || ferror(f)) ok = false;
    if (fclose(f) != 0) ok = false;
    return ok;
}

static bool seed_anki_samples(void)
{
    unsigned created = 0, kept = 0;
    for (size_t i = 0; i < sizeof(anki_samples) / sizeof(anki_samples[0]); ++i) {
        char path[256], temp[272];
        int n = snprintf(path, sizeof(path), MOUNT_POINT "/.deepstoa/anki/%s", anki_samples[i].path);
        if (n < 0 || n >= sizeof(path) || !create_parent_dirs(path)) return false;
        struct stat st;
        if (stat(path, &st) == 0) {
            if (!S_ISREG(st.st_mode)) return false;
            ESP_LOGI(TAG, "ANKI KEEP (%s): %s",
                     sample_matches(path, i) ? "verified sample" : "existing content", path);
            ++kept;
            continue;
        }
        if (errno != ENOENT) return false;
        snprintf(temp, sizeof(temp), "%s.seed.tmp", path);
        FILE *f = fopen(temp, "wb");
        if (!f) return false;
        bool ok = fwrite(anki_samples[i].data, 1, anki_samples[i].size, f) == anki_samples[i].size;
        if (fflush(f) != 0 || fsync(fileno(f)) != 0) ok = false;
        if (fclose(f) != 0) ok = false;
        if (ok) ok = sample_matches(temp, i);
        if (!ok || rename(temp, path) != 0) { unlink(temp); return false; }
        ++created;
        ESP_LOGI(TAG, "ANKI CREATED + VERIFIED: %s (%u bytes)", path, (unsigned)anki_samples[i].size);
    }
    ESP_LOGI(TAG, "ANKI SAMPLES READY: created=%u kept=%u; root=" MOUNT_POINT "/.deepstoa/anki", created, kept);
    return true;
}

/* Archive only our unchanged Chinese samples. Modified cards stay untouched.
 * Hidden backups are excluded from the Anki source scan. */
static bool archive_legacy_samples(void)
{
    const char *root = MOUNT_POINT "/.deepstoa/anki";
    unsigned archived = 0;
    for (size_t i = 0; i < sizeof(legacy_samples) / sizeof(legacy_samples[0]); ++i) {
        char path[256], backup[320];
        snprintf(path, sizeof(path), "%s/%s", root, legacy_samples[i].path);
        FILE *f = fopen(path, "rb");
        if (!f) { if (errno == ENOENT) continue; return false; }
        uint32_t hash = UINT32_C(2166136261);
        size_t size = 0;
        int b;
        while ((b = fgetc(f)) != EOF) { hash = (hash ^ (unsigned char)b) * UINT32_C(16777619); ++size; }
        bool ok = !ferror(f);
        if (fclose(f) != 0) ok = false;
        if (!ok) return false;
        if (size != legacy_samples[i].size || hash != legacy_samples[i].hash) {
            ESP_LOGW(TAG, "ANKI KEEP modified old sample: %s", path);
            continue;
        }
        snprintf(backup, sizeof(backup), "%s/.sample_backup_zh/%s", root, legacy_samples[i].path);
        struct stat st;
        if (stat(backup, &st) == 0 || errno != ENOENT || !create_parent_dirs(backup) ||
            rename(path, backup) != 0) return false;
        ESP_LOGI(TAG, "ANKI ARCHIVED old sample: %s", path);
        ++archived;
        // Remove only empty ancestors, stopping at the Anki source root.
        char *slash;
        while ((slash = strrchr(path, '/')) != NULL && (size_t)(slash - path) > strlen(root)) {
            *slash = '\0';
            if (rmdir(path) != 0) break;
        }
    }
    ESP_LOGI(TAG, "ANKI ENGLISH MIGRATION READY: archived=%u", archived);
    return true;
}

static bool audit_anki_sources(void)
{
    typedef char source_path_t[256];
    source_path_t *paths = calloc(100, sizeof(*paths));
    if (!paths) return false;
    unsigned pending = 1, files = 0, non_ascii = 0;
    bool ok = true;
    snprintf(paths[0], sizeof(paths[0]), MOUNT_POINT "/.deepstoa/anki");
    while (pending && ok) {
        char folder[256];
        snprintf(folder, sizeof(folder), "%s", paths[--pending]);
        DIR *dir = opendir(folder);
        if (!dir) { ok = false; break; }
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_name[0] == '.') continue;
            char path[256];
            int n = snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
            struct stat st;
            if (n < 0 || n >= sizeof(path) || stat(path, &st) != 0) { ok = false; break; }
            if (S_ISDIR(st.st_mode)) {
                ESP_LOGI(TAG, "ANKI FOLDER: %s", path);
                if (pending == 100) { ok = false; break; }
                snprintf(paths[pending++], sizeof(paths[0]), "%s", path);
            } else if (S_ISREG(st.st_mode)) {
                const char *ext = strrchr(path, '.');
                if (!ext || strcasecmp(ext, ".txt")) continue;
                FILE *f = fopen(path, "rb");
                if (!f) { ok = false; break; }
                unsigned unsupported = 0;
                int b;
                while ((b = fgetc(f)) != EOF) if (b >= 128) ++unsupported;
                bool read_ok = !ferror(f);
                if (fclose(f) != 0) read_ok = false;
                if (!read_ok) { ok = false; break; }
                ++files;
                if (unsupported) ++non_ascii;
                ESP_LOGI(TAG, "ANKI SOURCE: %s; non-ASCII bytes=%u", path, unsupported);
            }
        }
        closedir(dir);
    }
    free(paths);
    ESP_LOGI(TAG, "ANKI AUDIT: visible TXT=%u non-ASCII TXT=%u complete=%d", files, non_ascii, ok);
    return ok;
}

static bool test_file_io(void)
{
    FILE *f = fopen(TEST_FILE, "w");
    if (!f) {
        ESP_LOGE(TAG, "cannot open %s for write", TEST_FILE);
        return false;
    }
    size_t len = strlen(TEST_TEXT);
    bool ok = fwrite(TEST_TEXT, 1, len, f) == len;
    fclose(f);
    if (!ok) return false;

    char buf[sizeof(TEST_TEXT)] = {0};
    f = fopen(TEST_FILE, "r");
    if (!f) return false;
    ok = fread(buf, 1, len, f) == len && memcmp(buf, TEST_TEXT, len) == 0;
    fclose(f);
    unlink(TEST_FILE);
    return ok;
}

#endif

static sdmmc_card_t *mount_sd(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_4BIT;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = DEEPV1_PIN_SD_CLK;
    slot.cmd = DEEPV1_PIN_SD_CMD;
    slot.d0 = DEEPV1_PIN_SD_DAT0;
    slot.d1 = DEEPV1_PIN_SD_DAT1;
    slot.d2 = DEEPV1_PIN_SD_DAT2;
    slot.d3 = DEEPV1_PIN_SD_DAT3;
    slot.width = 4;
    /* The board has external 51 kOhm pull-ups.  Enable the ESP32-S3's
     * internal pull-ups as additional margin for this hardware test. */
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdmmc_mount(MOUNT_POINT, &host, &slot,
                                             &mount, &card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mount failed: %s (0x%x)", esp_err_to_name(err), err);
        return NULL;
    }
    return card;
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== DeepStoa V1.1 SDMMC test ===");
    ESP_LOGI(TAG, "CLK=%d CMD=%d D0=%d D1=%d D2=%d D3=%d; no card-detect pin",
             DEEPV1_PIN_SD_CLK, DEEPV1_PIN_SD_CMD, DEEPV1_PIN_SD_DAT0,
             DEEPV1_PIN_SD_DAT1, DEEPV1_PIN_SD_DAT2, DEEPV1_PIN_SD_DAT3);

    /* Enable the audio LDO before shared I2C initialization, as on the main
     * firmware. EN_POWER is an MCU GPIO on V1.1, not an AW9523 output. */
    gpio_config_t power_conf = {
        .pin_bit_mask = 1ULL << DEEPV1_PIN_EN_POWER,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&power_conf));
    ESP_ERROR_CHECK(gpio_set_level(DEEPV1_PIN_EN_POWER, 1));
    vTaskDelay(pdMS_TO_TICKS(20));

    esp_err_t err = aw9523_init(DEEPV1_I2C_PORT, DEEPV1_PIN_I2C_SDA,
                                DEEPV1_PIN_I2C_SCL, DEEPV1_PIN_IO_RESET,
                                DEEPV1_AW9523_ADDR);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AW9523 init failed: %s", esp_err_to_name(err));
        goto fail;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    sdmmc_card_t *card = mount_sd();
    if (!card) goto fail;
    sdmmc_card_print_info(stdout, card);
#ifndef T_SD_WRITE_WALLPAPER
    if (!test_file_io()) {
        ESP_LOGE(TAG, "file write/read verification failed");
        goto fail;
    }
#endif

    ESP_LOGI(TAG, "SD TEST PASSED");
#ifdef T_SD_WRITE_WALLPAPER
    if (!seed_wallpaper_samples()) goto fail;
    ESP_LOGI(TAG, "WALLPAPER PROVISIONING COMPLETE: physical SD files verified; safe to flash t_show_png");
#else
    if (!seed_anki_samples()) {
        ESP_LOGE(TAG, "Anki sample provisioning failed");
        goto fail;
    }
    if (!archive_legacy_samples()) {
        ESP_LOGE(TAG, "Old sample archival failed");
        goto fail;
    }
    if (!audit_anki_sources()) goto fail;
#endif
#ifdef CONFIG_T_SD_USB_MSC
    ESP_LOGI(TAG, "Local checks complete. Starting USB disk in 5 seconds; reopen the new CDC COM port for logs.");
    vTaskDelay(pdMS_TO_TICKS(5000));
    err = usb_sd_start(card);
    card = NULL;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB disk setup failed: %s", esp_err_to_name(err));
        goto fail;
    }
    while (1) {
        usb_sd_process();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
#else
    while (1) vTaskDelay(pdMS_TO_TICKS(5000));
#endif

fail:
    ESP_LOGE(TAG, "SD TEST FAILED");
    while (1) vTaskDelay(pdMS_TO_TICKS(5000));
}
