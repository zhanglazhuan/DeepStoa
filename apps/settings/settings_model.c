#include "app_storage.h"
// apps/settings/settings_model.c
// Settings data model with FlashDB persistence (Phase 1)

#include <string.h>
#include <stdlib.h>
#include <flashdb.h>
#include "esp_log.h"
#include "settings_app.h"
#include "settings_model.h"
#include "time_service.h"
#include "wifi_manager.h"

static const char *TAG = "settings_model";

// FlashDB keys (same as EPOS)
#define CFG_KEY_WALLPAPER  "cfg_wp"
#define CFG_KEY_DATETIME   "cfg_dt"
#define CFG_KEY_BATTERY    "cfg_bat"
#define CFG_KEY_UPDATE     "cfg_upd"

extern struct fdb_kvdb g_kvdb;

void settings_model_init(struct SettingsApp *app)
{
    app->model = (SettingsModel *)malloc(sizeof(SettingsModel));
    if (!app->model) return;
    memset(app->model, 0, sizeof(SettingsModel));

    struct fdb_blob blob;
    size_t read_len;

    // ── Wallpaper (load from flashDB or use defaults) ──────────────
    fdb_blob_make(&blob, &app->model->wallpaper, sizeof(app->model->wallpaper));
    read_len = app_storage_get_blob("settings", CFG_KEY_WALLPAPER, &blob);
    if (read_len == 0) {
        strcpy(app->model->wallpaper.lock_screen_type, "Default");
        strcpy(app->model->wallpaper.wallpaper_folder, "/sdcard/.deepstoa/wallpaper/images");
        strcpy(app->model->wallpaper.frequency, "5 minutes");
        strcpy(app->model->wallpaper.order, "Random");
    }

    if (!app->model->wallpaper.wallpaper_folder[0])
        strcpy(app->model->wallpaper.wallpaper_folder, "/sdcard/.deepstoa/wallpaper/images");

    // ── Datetime ────────────────────────────────────────────────────
    fdb_blob_make(&blob, &app->model->datetime, sizeof(app->model->datetime));
    read_len = app_storage_get_blob("settings", CFG_KEY_DATETIME, &blob);
    if (read_len == 0) {
        strcpy(app->model->datetime.date_type, "YYYY-MM-DD");
        app->model->datetime.hour_24_enabled = 1;
        strcpy(app->model->datetime.timezone,
               "(UTC+08:00) Beijing, Singapore, Kuala Lumpur, Perth");
    }

    /* The time service restores the authoritative 12/24h setting at boot. */
    app->model->datetime.hour_24_enabled = time_service_get_format_24h();

    // The system service owns the saved preference and boot restoration.
    app->model->wifi.enabled = wifi_manager_is_radio_on();
    app->model->wifi.state = wifi_is_connected() ? WIFI_UI_CONNECTED : WIFI_UI_DISCONNECTED;
    if (wifi_is_connected()) wifi_get_info(&app->model->wifi.current);

    // ── Battery ─────────────────────────────────────────────────────
    fdb_blob_make(&blob, &app->model->battery, sizeof(app->model->battery));
    read_len = app_storage_get_blob("settings", CFG_KEY_BATTERY, &blob);
    if (read_len == 0) {
        app->model->battery.battery_percentage_enabled = 1;
        app->model->battery.auto_sleep_minutes = 15;
    }

    // ── Update (OTA) ────────────────────────────────────────────────
    settings_model_load_update(&app->model->update);

    // ── Security (defaults, not yet persisted to flashDB) ───────────
    app->model->security.security_pin_enabled = 0;
    app->model->security.security_pin[0] = '\0';
    app->model->security.personal_info_enabled = 0;

    ESP_LOGI(TAG, "Model initialized from SD");
}

void settings_model_load_update(settings_model_update_t *out)
{
    memset(out, 0, sizeof(*out));
    struct fdb_blob blob;
    fdb_blob_make(&blob, out, sizeof(*out));
    if (app_storage_get_blob("settings", CFG_KEY_UPDATE, &blob) == 0) {
        out->auto_check_enabled = 0;
        out->manifest_url[0] = '\0';   // 空 = 用 OTA_DEFAULT_MANIFEST_URL
    }
    out->auto_check_enabled = 0; /* Legacy field retained for storage compatibility. */
    out->manifest_url[sizeof(out->manifest_url) - 1] = '\0';
    /* Migrate only the previous built-in development server, preserving
     * custom update sources. Automatic checks are disabled. */
    if (strcmp(out->manifest_url, "http://192.168.137.1:8000/api/ota/check") == 0 ||
        strcmp(out->manifest_url, "http://192.168.137.1:8010/api/ota/check") == 0)
        out->manifest_url[0] = '\0';
}

void settings_model_deinit(struct SettingsApp *app)
{
    if (app->model) {
        free(app->model);
        app->model = NULL;
    }
}

void settings_model_save_general(struct SettingsApp *app)
{
    struct fdb_blob blob;

    fdb_blob_make(&blob, &app->model->wallpaper, sizeof(app->model->wallpaper));
    app_storage_set_blob("settings", CFG_KEY_WALLPAPER, &blob);

    fdb_blob_make(&blob, &app->model->datetime, sizeof(app->model->datetime));
    app_storage_set_blob("settings", CFG_KEY_DATETIME, &blob);

    ESP_LOGI(TAG, "General settings saved to SD");
    lockscreen_set_preferences(&app->model->wallpaper);
}

void settings_model_save_battery(struct SettingsApp *app)
{
    struct fdb_blob blob;
    fdb_blob_make(&blob, &app->model->battery, sizeof(app->model->battery));
    app_storage_set_blob("settings", CFG_KEY_BATTERY, &blob);
    ESP_LOGI(TAG, "Battery settings saved to SD");
    lockscreen_set_idle_minutes(app->model->battery.auto_sleep_minutes);
}

void settings_model_save_update(struct SettingsApp *app)
{
    struct fdb_blob blob;
    fdb_blob_make(&blob, &app->model->update, sizeof(app->model->update));
    app_storage_set_blob("settings", CFG_KEY_UPDATE, &blob);
    ESP_LOGI(TAG, "Update settings saved to SD");
}
