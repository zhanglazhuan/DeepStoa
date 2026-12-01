// view_update: one navigable page.
#include <stdio.h>
#include <string.h>
#include <lvgl.h>
#include "esp_log.h"
#include "lv_bottom_sheet.h"
#include "lv_epd_region.h"
#include "lv_page.h"
#include "lv_toast.h"
#include "lv_ui_style_guide.h"
#include "page_navigator.h"
#include "settings_app.h"
#include "settings_controller.h"
#include "settings_model.h"
#include "settings_view.h"
#include "view_update.h"
#include "ota.h"
#include "wifi_manager.h"
#include "wifi_service.h"
#include "battery.h"

static const char *TAG = "settings_update";

typedef struct {
    lv_obj_t *result_zone, *check_btn, *screen;
    lv_bottom_sheet_t *sheet;
    ota_update_info_t target;
    lv_timer_t *status_poll;
    uintptr_t generation;
    ota_state_t observed_state;
} settings_update_ctx_t;

static settings_update_ctx_t s_settings_update_ctx;

static void toast(const char *msg) { lv_toast_show(msg, 3000); }

static void show_network_status(void)
{
    if (wifi_service_busy()) toast("Wi-Fi is busy. Please try again shortly");
    else if (!wifi_manager_is_radio_on()) toast("Turn on Wi-Fi in Settings > Wi-Fi");
    else toast("Wi-Fi not connected. Connect in Settings > Wi-Fi");
}

static const char *manifest_url_of(SettingsApp *app)
{
    /* 空串 = 用 ota.h 里的编译期默认地址 */
    return app->model->update.manifest_url[0] ? app->model->update.manifest_url : NULL;
}

static int current_battery_percent(void) { return battery_get_percent(); }

static void size_to_text(int bytes, char *out, size_t max)
{
    if (bytes <= 0) snprintf(out, max, "unknown size");
    else if (bytes < 1024 * 1024) snprintf(out, max, "%d KB", bytes / 1024);
    else snprintf(out, max, "%d.%d MB", bytes / (1024 * 1024),
                  (bytes % (1024 * 1024)) / (1024 * 1024 / 10));
}

static void close_sheet(void)
{
    if (s_settings_update_ctx.sheet) {
        lv_bottom_sheet_close(s_settings_update_ctx.sheet);
        s_settings_update_ctx.sheet = NULL;
    }
}

static void on_sheet_deleted(lv_event_t *e)
{
    if (s_settings_update_ctx.sheet == lv_event_get_user_data(e)) s_settings_update_ctx.sheet = NULL;
}

static lv_obj_t *open_sheet(const char *title)
{
    close_sheet();
    s_settings_update_ctx.sheet = lv_bottom_sheet_create(lv_screen_active());
    if (!s_settings_update_ctx.sheet) return NULL;

    lv_obj_add_event_cb(s_settings_update_ctx.sheet->overlay, on_sheet_deleted, LV_EVENT_DELETE, s_settings_update_ctx.sheet);
    lv_bottom_sheet_add_header(s_settings_update_ctx.sheet, title);

    lv_obj_t *content = lv_bottom_sheet_get_content(s_settings_update_ctx.sheet);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(content, 16, 0);
    lv_obj_set_style_pad_row(content, 12, 0);
    return content;
}

static void clear_result_zone(void)
{
    if (!s_settings_update_ctx.result_zone || !lv_obj_is_valid(s_settings_update_ctx.result_zone)) return;
    lv_obj_clean(s_settings_update_ctx.result_zone);
}

static void show_status(const char *text)
{
    if (!s_settings_update_ctx.result_zone || !lv_obj_is_valid(s_settings_update_ctx.result_zone)) return;
    lv_obj_clean(s_settings_update_ctx.result_zone);

    lv_obj_t *lbl = lv_label_create(s_settings_update_ctx.result_zone);
    lv_label_set_text(lbl, text);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl, LV_PCT(100));
    lv_obj_set_style_text_font(lbl, LV_FONT_TINY, 0);
}

static void add_changelog_lines(lv_obj_t *parent, const char *changelog, int max_lines)
{
    if (!changelog || !changelog[0]) return;

    char buf[OTA_CHANGELOG_LEN];
    snprintf(buf, sizeof(buf), "%s", changelog);

    int   shown = 0;
    char *line  = buf;
    for (char *p = buf; ; p++) {
        if (*p != '\n' && *p != '\0') continue;
        bool last = (*p == '\0');
        *p = '\0';
        if (line[0] && shown < max_lines) {
            lv_obj_t *lbl = lv_label_create(parent);
            lv_label_set_text(lbl, line);
            lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
            lv_obj_set_width(lbl, LV_PCT(100));
            lv_obj_set_style_text_font(lbl, LV_FONT_TINY, 0);
            shown++;
        }
        if (last || shown >= max_lines) break;
        line = p + 1;
    }
}

static void on_confirm_install(lv_event_t *e)
{
    SettingsApp *app = (SettingsApp *)lv_event_get_user_data(e);
    ESP_LOGI(TAG, "user confirmed install of v%s", s_settings_update_ctx.target.version);
    if (!ota_install_async(&s_settings_update_ctx.target)) {
        toast(ota_get_error()[0] ? ota_get_error() : "Cannot start update");
        return;
    }
    close_sheet();
    PAGE_NAVIGATE_TO(app, PAGE_UPDATES_DOWNLOAD, &s_settings_update_ctx.target);
}

static void on_cancel_install(lv_event_t *e)
{
    (void)e;
    close_sheet();
}

static void show_confirm_sheet(SettingsApp *app)
{
    char title[64];
    snprintf(title, sizeof(title), "Install v%s?", s_settings_update_ctx.target.version);

    lv_obj_t *content = open_sheet(title);
    if (!content) return;

    int battery = current_battery_percent();
    int min_batt = s_settings_update_ctx.target.min_battery > 0 ? s_settings_update_ctx.target.min_battery : 30;

    char notes[288];
    char size_text[32];
    size_to_text(s_settings_update_ctx.target.size, size_text, sizeof(size_text));
    /* 两条硬性要求放最前面 —— 用户大概率只看第一行 */
    snprintf(notes, sizeof(notes),
             "%s"
             "Battery must be at least %d%%, or connect the charger.\n"
             "Do not power off during the update.\n"
             "\n"
             "Downloads %s over Wi-Fi.\n"
             "Choose when to restart after the update is ready.",
             s_settings_update_ctx.target.mandatory ? "This is a required update.\n\n" : "",
             min_batt, size_text);

    lv_obj_t *lbl = lv_label_create(content);
    lv_label_set_text(lbl, notes);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl, LV_PCT(100));
    lv_obj_set_style_text_font(lbl, LV_FONT_TINY, 0);

    bool charging = battery_charging_is_known() && battery_is_charging();
    bool battery_ok = charging || battery >= min_batt;
    if (!battery_ok) {
        lv_obj_t *warn = lv_label_create(content);
        if (battery < 0) lv_label_set_text(warn, "Battery level unavailable. Connect the charger.");
        else lv_label_set_text_fmt(warn, "Battery is %d%% - charge before updating.", battery);
        lv_label_set_long_mode(warn, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(warn, LV_PCT(100));
        lv_obj_set_style_text_font(warn, LV_FONT_TINY, 0);
    }

    lv_obj_t *confirm = lv_button_create(content);
    ui_style_set_btn_primary(confirm);
    lv_obj_set_size(confirm, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_t *cl = lv_label_create(confirm);
    lv_label_set_text(cl, "Confirm");
    lv_obj_center(cl);
    if (battery_ok) {
        lv_obj_add_event_cb(confirm, on_confirm_install, LV_EVENT_CLICKED, app);
    } else {
        lv_obj_add_state(confirm, LV_STATE_DISABLED);
    }

    lv_obj_t *cancel = lv_button_create(content);
    ui_style_set_btn_secondary(cancel);
    lv_obj_set_size(cancel, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(cancel, on_cancel_install, LV_EVENT_CLICKED, app);
    lv_obj_t *xl = lv_label_create(cancel);
    lv_label_set_text(xl, "Cancel");
    lv_obj_center(xl);
}

static void on_install_clicked(lv_event_t *e)
{
    SettingsApp *app = (SettingsApp *)lv_event_get_user_data(e);

    const ota_update_info_t *info = ota_get_pending();
    if (!info) { toast("No update available"); return; }

    s_settings_update_ctx.target = *info;          /* 拷一份，后面全程用这份，不再看 pending */
    ota_state_t state = ota_get_state();
    if (state == OTA_READY || state == OTA_DOWNLOADING || state == OTA_VERIFYING) {
        PAGE_NAVIGATE_TO(app, PAGE_UPDATES_DOWNLOAD, &s_settings_update_ctx.target);
        return;
    }
    show_confirm_sheet(app);
}

static void render_update_card(SettingsApp *app, const ota_update_info_t *info)
{
    if (!s_settings_update_ctx.result_zone || !lv_obj_is_valid(s_settings_update_ctx.result_zone)) return;
    lv_obj_clean(s_settings_update_ctx.result_zone);

    /* 描边卡片。NomadCast 用 0xCCCCCC 的浅灰边把"新版本"这块圈出来，
     * 1bit 屏上没有灰，改 1px 黑边 —— 和本工程"普通卡片 1px"的约定一致。 */
    lv_obj_t *card = lv_obj_create(s_settings_update_ctx.result_zone);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_white(), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_black(), 0);
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_set_style_pad_all(card, 12, 0);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);

    /* 信息区和按钮区分开，信息区行距更紧 */
    lv_obj_t *info_box = lv_obj_create(card);
    lv_obj_remove_style_all(info_box);
    lv_obj_set_width(info_box, LV_PCT(100));
    lv_obj_set_height(info_box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(info_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(info_box, 4, 0);
    lv_obj_remove_flag(info_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(info_box, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(info_box);
    lv_label_set_text_fmt(title, "New version: %s", info->version);
    lv_obj_set_style_text_font(title, LV_FONT_SMALL, 0);

    if (info->date[0]) {
        lv_obj_t *date = lv_label_create(info_box);
        lv_label_set_text_fmt(date, "Released: %s", info->date);
        lv_obj_set_style_text_font(date, LV_FONT_TINY, 0);
    }

    char size_text[32];
    size_to_text(info->size, size_text, sizeof(size_text));
    lv_obj_t *size_lbl = lv_label_create(info_box);
    lv_label_set_text_fmt(size_lbl, "Size: %s", size_text);
    lv_obj_set_style_text_font(size_lbl, LV_FONT_TINY, 0);

    if (info->mandatory) {
        lv_obj_t *req = lv_label_create(info_box);
        lv_label_set_text(req, LV_SYMBOL_WARNING " Required update");
        lv_obj_set_style_text_font(req, LV_FONT_TINY, 0);
    }

    /* changelog 最多 3 条，每条单行截断 —— 卡片高度可预期，不会把按钮挤出屏幕 */
    add_changelog_lines(info_box, info->changelog, 3);

    lv_obj_t *install = lv_button_create(card);
    ui_style_set_btn_primary(install);
    lv_obj_set_size(install, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(install, on_install_clicked, LV_EVENT_CLICKED, app);
    lv_obj_t *il = lv_label_create(install);
    ota_state_t state = ota_get_state();
    lv_label_set_text(il, state == OTA_READY ? "Restart update" :
                          (state == OTA_DOWNLOADING || state == OTA_VERIFYING) ? "View progress" : "Download & Install");
    lv_obj_center(il);
}

static void on_check_done(ota_check_result_t result, const ota_update_info_t *info,
                          void *user_data)
{
    if ((uintptr_t)user_data != s_settings_update_ctx.generation) return;
    SettingsApp *app = &g_settings_app;
    if (!app->view || !app->model) return;
    s_settings_update_ctx.observed_state = ota_get_state();

    /* 查更新过程中用户可能已经退出这一页了 */
    if (!s_settings_update_ctx.result_zone || !lv_obj_is_valid(s_settings_update_ctx.result_zone)) return;
    if (s_settings_update_ctx.check_btn && lv_obj_is_valid(s_settings_update_ctx.check_btn)) {
        lv_obj_clear_state(s_settings_update_ctx.check_btn, LV_STATE_DISABLED);
    }

    switch (result) {
    case OTA_CHECK_UPDATE_AVAILABLE:
        render_update_card(app, info);
        break;
    case OTA_CHECK_UP_TO_DATE: {
        char status[96];
        snprintf(status, sizeof(status), "Already up to date. Current version: %s", ota_running_version());
        show_status(status);
        break;
    }
    case OTA_CHECK_ERR_OFFLINE:
        clear_result_zone();
        show_network_status();
        break;
    case OTA_CHECK_ERR_NO_URL:
        clear_result_zone();
        toast("Update URL not configured");
        break;
    case OTA_CHECK_ERR_NETWORK:
        clear_result_zone();
        lv_toast_show("Server unreachable", 5000);
        break;
    case OTA_CHECK_ERR_PARSE:
        clear_result_zone();
        toast("Invalid server response");
        break;
    case OTA_CHECK_ERR_BUSY:
        clear_result_zone();
        toast("A check is already running");
        break;
    case OTA_CHECK_ERR_TIME:
        clear_result_zone();
        toast("Set device time or connect to sync");
        break;
    }
}

static void poll_update_state(lv_timer_t *timer)
{
    SettingsApp *app = lv_timer_get_user_data(timer);
    ota_state_t state = ota_get_state();
    if (state == s_settings_update_ctx.observed_state) return;
    s_settings_update_ctx.observed_state = state;
    bool blocked = state == OTA_CHECKING || state == OTA_DOWNLOADING || state == OTA_VERIFYING || state == OTA_READY;
    if (blocked) lv_obj_add_state(s_settings_update_ctx.check_btn, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_settings_update_ctx.check_btn, LV_STATE_DISABLED);
    if (state == OTA_CHECKING) show_status("Checking...");
    else {
        const ota_update_info_t *pending = ota_get_pending();
        if (pending) render_update_card(app, pending);
        else if (state == OTA_IDLE) clear_result_zone();
    }
}

static void on_check_clicked(lv_event_t *e)
{
    SettingsApp *app = (SettingsApp *)lv_event_get_user_data(e);

    if (!wifi_is_connected()) {
        show_network_status();
        return;
    }

    /* 这条是常驻的：查更新要几秒，墨水屏上没有转圈动画，
     * 必须留一行字告诉用户点下去了 —— toast 3 秒就没了，撑不到结果回来。 */
    show_status("Checking...");
    if (s_settings_update_ctx.check_btn) lv_obj_add_state(s_settings_update_ctx.check_btn, LV_STATE_DISABLED);

    if (!ota_check_async(manifest_url_of(app), on_check_done, (void *)s_settings_update_ctx.generation)) {
        if (s_settings_update_ctx.check_btn) lv_obj_clear_state(s_settings_update_ctx.check_btn, LV_STATE_DISABLED);
        show_status(ota_get_error()[0] ? ota_get_error() : "Cannot check for updates");
    }
}

static void on_update_page_delete(lv_event_t *e)
{
    if (lv_event_get_target(e) != s_settings_update_ctx.screen) return;
    ota_cancel_check_callback((void *)s_settings_update_ctx.generation);
    if (s_settings_update_ctx.status_poll) { lv_timer_delete(s_settings_update_ctx.status_poll); s_settings_update_ctx.status_poll = NULL; }
    s_settings_update_ctx.screen = NULL;
    s_settings_update_ctx.result_zone = NULL;
    s_settings_update_ctx.check_btn   = NULL;
    close_sheet();
}

static lv_obj_t *build_update_page(void *handle, void *user_data)
{
    (void)user_data;
    SettingsApp *app = handle;
    Page page = lv_page_create("Update", true,
                               page_navigator_navigate_back, &app->view->page_nav);
    s_settings_update_ctx.screen = page.screen;
    ++s_settings_update_ctx.generation;
    if (!s_settings_update_ctx.generation) ++s_settings_update_ctx.generation;
    lv_obj_t *cont = page.container;
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_gap(cont, 16, 0);

    /* 当前版本 */
    lv_obj_t *cur_title = lv_label_create(cont);
    lv_label_set_text(cur_title, "Current version");

    lv_obj_t *cur_ver = lv_label_create(cont);
    lv_label_set_text(cur_ver, ota_running_version());

    /* 查更新 —— 白底描边，不抢 Download & Install 的强调 */
    s_settings_update_ctx.check_btn = lv_button_create(cont);
    ui_style_set_btn_secondary(s_settings_update_ctx.check_btn);
    lv_obj_set_style_bg_opa(s_settings_update_ctx.check_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_settings_update_ctx.check_btn, lv_color_white(), 0);
    lv_obj_set_size(s_settings_update_ctx.check_btn, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(s_settings_update_ctx.check_btn, on_check_clicked, LV_EVENT_CLICKED, app);
    lv_obj_t *cb_lbl = lv_label_create(s_settings_update_ctx.check_btn);
    lv_label_set_text(cb_lbl, "Check for Update");
    lv_obj_center(cb_lbl);

    /* 动态区：检查结果 / 新版本卡片 */
    s_settings_update_ctx.result_zone = lv_obj_create(cont);
    lv_obj_remove_style_all(s_settings_update_ctx.result_zone);
    lv_obj_set_width(s_settings_update_ctx.result_zone, LV_PCT(100));
    lv_obj_set_height(s_settings_update_ctx.result_zone, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_settings_update_ctx.result_zone, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_settings_update_ctx.result_zone, 8, 0);

    /* Restore a manually discovered update or an installation in progress. */
    const ota_update_info_t *pending = ota_get_pending();
    if (pending) render_update_card(app, pending);
    s_settings_update_ctx.observed_state = (ota_state_t)-1;
    s_settings_update_ctx.status_poll = lv_timer_create(poll_update_state, 500, app);
    if (s_settings_update_ctx.status_poll) poll_update_state(s_settings_update_ctx.status_poll);

    lv_obj_add_event_cb(page.screen, on_update_page_delete, LV_EVENT_DELETE, NULL);
    return page.screen;
}

void settings_view_update_init_registry(struct SettingsApp *app)
{
    PAGE_REGISTE(app, PAGE_UPDATES, build_update_page);
}
