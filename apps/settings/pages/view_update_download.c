// view_update_download: one navigable page.
#include <stdio.h>
#include <string.h>
#include <lvgl.h>
#include "lv_bottom_sheet.h"
#include "lv_epd_region.h"
#include "lv_page.h"
#include "lv_toast.h"
#include "lv_ui_style_guide.h"
#include "page_navigator.h"
#include "settings_app.h"
#include "settings_view.h"
#include "ota.h"
#include "view_update_download.h"

typedef struct {
    lv_bottom_sheet_t *sheet;
    lv_obj_t *progress_zone, *bar, *pct_label, *hint_label, *action_zone, *screen;
    lv_timer_t *poll;
    int shown_pct;
    ota_update_info_t target;
} settings_download_ctx_t;

static settings_download_ctx_t s_settings_download_ctx = {.shown_pct = -1};
static void poll_progress(lv_timer_t *timer);

static void toast(const char *msg) { lv_toast_show(msg, 3000); }

static void close_sheet(void)
{
    if (s_settings_download_ctx.sheet) {
        lv_bottom_sheet_close(s_settings_download_ctx.sheet);
        s_settings_download_ctx.sheet = NULL;
    }
}

static void on_sheet_deleted(lv_event_t *e)
{
    if (s_settings_download_ctx.sheet == lv_event_get_user_data(e)) s_settings_download_ctx.sheet = NULL;
}

static lv_obj_t *open_sheet(const char *title)
{
    close_sheet();
    s_settings_download_ctx.sheet = lv_bottom_sheet_create(lv_screen_active());
    if (!s_settings_download_ctx.sheet) return NULL;

    lv_obj_add_event_cb(s_settings_download_ctx.sheet->overlay, on_sheet_deleted, LV_EVENT_DELETE, s_settings_download_ctx.sheet);
    lv_bottom_sheet_add_header(s_settings_download_ctx.sheet, title);

    lv_obj_t *content = lv_bottom_sheet_get_content(s_settings_download_ctx.sheet);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(content, 16, 0);
    lv_obj_set_style_pad_row(content, 12, 0);
    return content;
}

static void on_restart_now(lv_event_t *e)
{
    (void)e;
    close_sheet();
    ota_apply_and_reboot();
}

static void on_restart_later(lv_event_t *e)
{
    SettingsApp *app = (SettingsApp *)lv_event_get_user_data(e);
    close_sheet();
    /* Keep the verified target so Update can offer Restart when reopened. */
    page_navigator_navigate_pop(&app->view->page_nav, app);
    toast("Restart later to finish updating");
}

static void show_restart_sheet(SettingsApp *app)
{
    lv_obj_t *content = open_sheet("Update ready");
    if (!content) return;

    char msg[128];
    snprintf(msg, sizeof(msg),
             "v%s is installed. It takes effect after a restart.", s_settings_download_ctx.target.version);
    lv_obj_t *lbl = lv_label_create(content);
    lv_label_set_text(lbl, msg);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl, LV_PCT(100));
    lv_obj_set_style_text_font(lbl, LV_FONT_TINY, 0);

    lv_obj_t *now = lv_button_create(content);
    ui_style_set_btn_primary(now);
    lv_obj_set_size(now, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(now, on_restart_now, LV_EVENT_CLICKED, app);
    lv_obj_t *nl = lv_label_create(now);
    lv_label_set_text(nl, "Restart now");
    lv_obj_center(nl);

    lv_obj_t *later = lv_button_create(content);
    ui_style_set_btn_secondary(later);
    lv_obj_set_size(later, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(later, on_restart_later, LV_EVENT_CLICKED, app);
    lv_obj_t *ll = lv_label_create(later);
    lv_label_set_text(ll, "Later");
    lv_obj_center(ll);
}

static void on_retry_clicked(lv_event_t *e)
{
    SettingsApp *app = lv_event_get_user_data(e);
    if (!ota_install_async(&s_settings_download_ctx.target)) { toast(ota_get_error()); return; }
    // The Retry button is the current event target; hide it until the timer
    // rebuilds the actions instead of deleting it during its own callback.
    if (s_settings_download_ctx.action_zone && lv_obj_is_valid(s_settings_download_ctx.action_zone)) lv_obj_add_flag(s_settings_download_ctx.action_zone, LV_OBJ_FLAG_HIDDEN);
    s_settings_download_ctx.shown_pct = -1;
    if (s_settings_download_ctx.bar) lv_bar_set_value(s_settings_download_ctx.bar, 0, LV_ANIM_OFF);
    if (s_settings_download_ctx.pct_label) lv_label_set_text(s_settings_download_ctx.pct_label, "0%");
    if (s_settings_download_ctx.hint_label) lv_label_set_text(s_settings_download_ctx.hint_label, "Downloading...");
    epd_region_begin_focus(s_settings_download_ctx.screen, s_settings_download_ctx.progress_zone);
    if (!s_settings_download_ctx.poll) s_settings_download_ctx.poll = lv_timer_create(poll_progress, 1000, app);
}

static void on_back_clicked(lv_event_t *e)
{
    SettingsApp *app = (SettingsApp *)lv_event_get_user_data(e);
    page_navigator_navigate_pop(&app->view->page_nav, app);
}

static void show_failure_actions(SettingsApp *app)
{
    if (!s_settings_download_ctx.action_zone || !lv_obj_is_valid(s_settings_download_ctx.action_zone)) return;
    lv_obj_clean(s_settings_download_ctx.action_zone);
    lv_obj_remove_flag(s_settings_download_ctx.action_zone, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *retry = lv_button_create(s_settings_download_ctx.action_zone);
    ui_style_set_btn_primary(retry);
    lv_obj_set_size(retry, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(retry, on_retry_clicked, LV_EVENT_CLICKED, app);
    lv_obj_t *rl = lv_label_create(retry);
    lv_label_set_text(rl, "Retry");
    lv_obj_center(rl);

    lv_obj_t *back = lv_button_create(s_settings_download_ctx.action_zone);
    ui_style_set_btn_secondary(back);
    lv_obj_set_size(back, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(back, on_back_clicked, LV_EVENT_CLICKED, app);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, "Back");
    lv_obj_center(bl);
}

static void show_ready_actions(SettingsApp *app)
{
    if (!s_settings_download_ctx.action_zone || !lv_obj_is_valid(s_settings_download_ctx.action_zone)) return;
    lv_obj_clean(s_settings_download_ctx.action_zone);
    lv_obj_remove_flag(s_settings_download_ctx.action_zone, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *now = lv_button_create(s_settings_download_ctx.action_zone);
    ui_style_set_btn_primary(now);
    lv_obj_set_size(now, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(now, on_restart_now, LV_EVENT_CLICKED, app);
    lv_obj_t *nl = lv_label_create(now);
    lv_label_set_text(nl, "Restart now");
    lv_obj_center(nl);

    lv_obj_t *later = lv_button_create(s_settings_download_ctx.action_zone);
    ui_style_set_btn_secondary(later);
    lv_obj_set_size(later, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(later, on_restart_later, LV_EVENT_CLICKED, app);
    lv_obj_t *ll = lv_label_create(later);
    lv_label_set_text(ll, "Later");
    lv_obj_center(ll);
}

static void poll_progress(lv_timer_t *t)
{
    SettingsApp *app = (SettingsApp *)lv_timer_get_user_data(t);
    if (!s_settings_download_ctx.bar || !lv_obj_is_valid(s_settings_download_ctx.bar)) return;

    switch (ota_get_state()) {
    case OTA_DOWNLOADING:
    case OTA_VERIFYING: {
        int pct = ota_get_progress();
        const char *hint = ota_get_state() == OTA_VERIFYING ? "Verifying update..." : "Downloading...";
        bool hint_changed = strcmp(lv_label_get_text(s_settings_download_ctx.hint_label), hint) != 0;
        if (hint_changed) lv_label_set_text(s_settings_download_ctx.hint_label, hint);
        if (pct == s_settings_download_ctx.shown_pct && !hint_changed) return;
        s_settings_download_ctx.shown_pct = pct;
        lv_bar_set_value(s_settings_download_ctx.bar, pct, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_settings_download_ctx.pct_label, "%d%%", pct);
        epd_region_flush_obj(s_settings_download_ctx.progress_zone);
        break;
    }
    case OTA_READY:
        lv_bar_set_value(s_settings_download_ctx.bar, 100, LV_ANIM_OFF);
        lv_label_set_text(s_settings_download_ctx.pct_label, "100%");
        lv_label_set_text(s_settings_download_ctx.hint_label, "Installed");
        lv_timer_del(t);
        s_settings_download_ctx.poll = NULL;
        epd_region_end();                        /* 退出局部刷新，整屏刷一次再弹窗 */
        show_ready_actions(app);
        show_restart_sheet(app);
        break;
    case OTA_FAILED:
        lv_label_set_text(s_settings_download_ctx.hint_label, ota_get_error()[0] ? ota_get_error()
                                                           : "Update failed");
        lv_timer_del(t);
        s_settings_download_ctx.poll = NULL;
        epd_region_end();
        show_failure_actions(app);
        break;
    default:
        break;
    }
}

static void on_download_page_delete(lv_event_t *e)
{
    if (lv_event_get_target(e) != s_settings_download_ctx.screen) return;
    s_settings_download_ctx.screen = NULL;
    if (s_settings_download_ctx.poll) { lv_timer_del(s_settings_download_ctx.poll); s_settings_download_ctx.poll = NULL; }
    epd_region_end();
    s_settings_download_ctx.progress_zone = NULL;
    s_settings_download_ctx.bar = NULL;
    s_settings_download_ctx.pct_label = NULL;
    s_settings_download_ctx.hint_label = NULL;
    s_settings_download_ctx.action_zone = NULL;
    close_sheet();
}

static lv_obj_t *build_download_page(void *handle, void *user_data)
{
    SettingsApp *app = handle;
    const ota_update_info_t *target = user_data ? user_data : ota_get_pending();
    if (!target) return NULL;
    s_settings_download_ctx.target = *target;
    /* 刷机中不给返回按钮 —— 误触返回不会中断后台任务，但会让用户以为取消了 */
    Page page = lv_page_create("Updating", false, NULL, NULL);
    s_settings_download_ctx.screen = page.screen;
    lv_obj_t *cont = page.container;
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(cont, 24, 0);
    lv_obj_set_style_pad_row(cont, 24, 0);
    lv_obj_set_flex_align(cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *warn = lv_label_create(cont);
    lv_label_set_text(warn, "Do not power off");
    lv_obj_set_style_text_font(warn, LV_FONT_SMALL, 0);

    char sub[96];
    snprintf(sub, sizeof(sub), "Installing v%s", s_settings_download_ctx.target.version);
    lv_obj_t *ver = lv_label_create(cont);
    lv_label_set_text(ver, sub);
    lv_obj_set_style_text_font(ver, LV_FONT_TINY, 0);

    /* 进度条 + 百分比包成一块，局部刷新只推这一块 */
    s_settings_download_ctx.progress_zone = lv_obj_create(cont);
    lv_obj_remove_style_all(s_settings_download_ctx.progress_zone);
    lv_obj_set_width(s_settings_download_ctx.progress_zone, LV_PCT(100));
    lv_obj_set_height(s_settings_download_ctx.progress_zone, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_settings_download_ctx.progress_zone, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_settings_download_ctx.progress_zone, 12, 0);
    lv_obj_set_flex_align(s_settings_download_ctx.progress_zone, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_settings_download_ctx.bar = lv_bar_create(s_settings_download_ctx.progress_zone);
    lv_obj_set_size(s_settings_download_ctx.bar, LV_PCT(90), 16);
    lv_bar_set_range(s_settings_download_ctx.bar, 0, 100);
    lv_bar_set_value(s_settings_download_ctx.bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(s_settings_download_ctx.bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_settings_download_ctx.bar, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_settings_download_ctx.bar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_settings_download_ctx.bar, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_settings_download_ctx.bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_settings_download_ctx.bar, lv_color_black(), LV_PART_INDICATOR);

    s_settings_download_ctx.pct_label = lv_label_create(s_settings_download_ctx.progress_zone);
    lv_label_set_text(s_settings_download_ctx.pct_label, "0%");
    lv_obj_set_style_text_font(s_settings_download_ctx.pct_label, LV_FONT_SMALL, 0);

    s_settings_download_ctx.hint_label = lv_label_create(s_settings_download_ctx.progress_zone);
    lv_label_set_text(s_settings_download_ctx.hint_label, "Downloading...");
    lv_label_set_long_mode(s_settings_download_ctx.hint_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_settings_download_ctx.hint_label, LV_PCT(100));
    lv_obj_set_style_text_align(s_settings_download_ctx.hint_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_settings_download_ctx.hint_label, LV_FONT_TINY, 0);

    /* 失败时在这里放 Retry / Back */
    s_settings_download_ctx.action_zone = lv_obj_create(cont);
    lv_obj_remove_style_all(s_settings_download_ctx.action_zone);
    lv_obj_set_width(s_settings_download_ctx.action_zone, LV_PCT(100));
    lv_obj_set_height(s_settings_download_ctx.action_zone, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_settings_download_ctx.action_zone, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_settings_download_ctx.action_zone, 12, 0);

    s_settings_download_ctx.shown_pct = -1;
    lv_obj_add_event_cb(page.screen, on_download_page_delete, LV_EVENT_DELETE, NULL);

    /* 整页只有进度条那块在变 —— 把面板刷新窗口钉死在那儿，
     * 否则每秒整屏闪一次，墨水屏上非常难看。 */
    epd_region_begin_focus(page.screen, s_settings_download_ctx.progress_zone);
    s_settings_download_ctx.poll = lv_timer_create(poll_progress, 1000, app);

    return page.screen;
}

void settings_view_update_download_init_registry(struct SettingsApp *app)
{
    PAGE_REGISTE(app, PAGE_UPDATES_DOWNLOAD, build_download_page);
}
