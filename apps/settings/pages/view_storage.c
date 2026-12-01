// apps/settings/pages/view_storage.c
// SD card capacity from the mounted filesystem.

#include <lvgl.h>
#include "lv_page.h"
#include "lv_floating_button.h"
#include "page_navigator.h"
#include "settings_app.h"
#include "settings_view.h"
#include "fs_control.h"
#include "usb_storage.h"
#include "sd_access_guard.h"
#include "lv_ui_style_guide.h"
#include "lv_bottom_sheet.h"
#include "lv_toast.h"
#include "esp_system.h"
#include <stdlib.h>
#include <string.h>

LV_IMAGE_DECLARE(refresh);

static void refresh_storage(lv_obj_t *label, lv_obj_t *bar)
{
    uint64_t total = 0, used = 0;
    if (fs_control_is_mounted()) fs_control_get_usage(&total, &used);
    if (total == 0) {
        lv_label_set_text(label, fs_control_is_mounted()
                          ? "SD card capacity unavailable"
                          : "SD card not mounted");
        lv_bar_set_value(bar, 0, LV_ANIM_OFF);
        return;
    }
    lv_label_set_text_fmt(label, "Used: %llu / %llu MiB",
                          (unsigned long long)(used / (1024U * 1024U)),
                          (unsigned long long)(total / (1024U * 1024U)));
    lv_bar_set_value(bar, (int)((double)used * 100.0 / (double)total),
                     LV_ANIM_OFF);
}

static void on_refresh(lv_event_t *event)
{
    lv_obj_t *bar = lv_event_get_user_data(event);
    refresh_storage(lv_obj_get_user_data(bar), bar);
}

typedef struct {
    lv_obj_t *section, *sw, *hint, *capacity, *bar;
    lv_timer_t *timer;
    usb_storage_state_t shown_state;
} storage_usb_view_t;

typedef struct {
    lv_obj_t *mode, *mode_title, *mode_hint, *mode_switch, *recover;
    lv_timer_t *mode_timer;
    lv_bottom_sheet_t *confirm;
    usb_storage_state_t mode_state;
    bool mode_host;
} settings_storage_ctx_t;

static settings_storage_ctx_t s_settings_storage_ctx = {.mode_state = (usb_storage_state_t)-1};
static void refresh_mode(lv_timer_t *timer);

static void close_confirmation(void)
{
    if (s_settings_storage_ctx.confirm) { lv_bottom_sheet_close(s_settings_storage_ctx.confirm); s_settings_storage_ctx.confirm = NULL; }
}
static void confirmation_deleted(lv_event_t *e)
{
    if (s_settings_storage_ctx.confirm == lv_event_get_user_data(e)) s_settings_storage_ctx.confirm = NULL;
}
static lv_obj_t *confirmation(const char *title, const char *message)
{
    close_confirmation();
    s_settings_storage_ctx.confirm = lv_bottom_sheet_create(lv_layer_sys());
    if (!s_settings_storage_ctx.confirm) return NULL;
    lv_obj_add_event_cb(s_settings_storage_ctx.confirm->overlay, confirmation_deleted, LV_EVENT_DELETE, s_settings_storage_ctx.confirm);
    lv_bottom_sheet_add_header(s_settings_storage_ctx.confirm, title);
    lv_obj_t *body = lv_bottom_sheet_get_content(s_settings_storage_ctx.confirm);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, 16, 0);
    lv_obj_set_style_pad_row(body, 14, 0);
    lv_obj_t *text = lv_label_create(body);
    lv_obj_set_width(text, LV_PCT(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(text, LV_FONT_SMALL, 0);
    lv_label_set_text(text, message);
    return body;
}
static void cancel_confirmation(lv_event_t *e) { (void)e; close_confirmation(); }
static void action_button(lv_obj_t *parent, const char *text, bool primary, lv_event_cb_t cb)
{
    lv_obj_t *button = lv_button_create(parent);
    if (primary) ui_style_set_btn_primary(button); else ui_style_set_btn_secondary(button);
    lv_obj_set_size(button, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_center(label);
}
static void finish_usb(lv_event_t *e)
{
    (void)e;
    close_confirmation();
    usb_storage_disable();
    refresh_mode(NULL);
}
static void on_mode_switch(lv_event_t *e)
{
    (void)e;
    lv_obj_add_state(s_settings_storage_ctx.mode_switch, LV_STATE_CHECKED);
    lv_obj_t *body = confirmation("End USB drive mode?",
        "First eject the SD card on your computer.\n\n"
        "The device will finish pending writes and restart to reload the SD card.");
    if (!body) return;
    action_button(body, "Ejected - restart device", true, finish_usb);
    action_button(body, "Cancel", false, cancel_confirmation);
}
static void restart_recovery(lv_event_t *e) { (void)e; esp_restart(); }
static bool create_mode(void)
{
    if (s_settings_storage_ctx.mode) return true;
    /* System layer keeps SD-backed apps inaccessible, including alarms/swipes. */
    s_settings_storage_ctx.mode = lv_obj_create(lv_layer_sys());
    if (!s_settings_storage_ctx.mode) return false;
    lv_obj_remove_style_all(s_settings_storage_ctx.mode);
    lv_obj_set_size(s_settings_storage_ctx.mode, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_settings_storage_ctx.mode, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_settings_storage_ctx.mode, lv_color_white(), 0);
    lv_obj_set_style_pad_all(s_settings_storage_ctx.mode, 24, 0);
    lv_obj_set_style_pad_row(s_settings_storage_ctx.mode, 20, 0);
    lv_obj_set_style_text_font(s_settings_storage_ctx.mode, LV_FONT_SMALL, 0);
    lv_obj_set_flex_flow(s_settings_storage_ctx.mode, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_settings_storage_ctx.mode, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(s_settings_storage_ctx.mode, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_settings_storage_ctx.mode, LV_OBJ_FLAG_SCROLLABLE);
    s_settings_storage_ctx.mode_title = lv_label_create(s_settings_storage_ctx.mode);
    s_settings_storage_ctx.mode_hint = lv_label_create(s_settings_storage_ctx.mode);
    lv_obj_set_width(s_settings_storage_ctx.mode_hint, LV_PCT(100));
    lv_label_set_long_mode(s_settings_storage_ctx.mode_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_settings_storage_ctx.mode_hint, LV_TEXT_ALIGN_CENTER, 0);
    s_settings_storage_ctx.mode_switch = lv_switch_create(s_settings_storage_ctx.mode);
    ui_style_set_switch(s_settings_storage_ctx.mode_switch);
    lv_obj_add_event_cb(s_settings_storage_ctx.mode_switch, on_mode_switch, LV_EVENT_VALUE_CHANGED, NULL);
    s_settings_storage_ctx.recover = lv_button_create(s_settings_storage_ctx.mode);
    ui_style_set_btn_primary(s_settings_storage_ctx.recover);
    lv_obj_set_size(s_settings_storage_ctx.recover, LV_PCT(100), UI_BTN_H_LARGE);
    lv_obj_add_event_cb(s_settings_storage_ctx.recover, restart_recovery, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(s_settings_storage_ctx.recover);
    lv_label_set_text(label, "Restart device"); lv_obj_center(label);
    lv_obj_add_flag(s_settings_storage_ctx.recover, LV_OBJ_FLAG_HIDDEN);
    s_settings_storage_ctx.mode_state = (usb_storage_state_t)-1;
    return true;
}
static void refresh_mode(lv_timer_t *timer)
{
    (void)timer;
    if (!s_settings_storage_ctx.mode) return;
    usb_storage_state_t state = usb_storage_state();
    bool host = usb_storage_enumerated();
    if (!sd_access_guard_is_blocked()) {
        close_confirmation();
        lv_obj_delete(s_settings_storage_ctx.mode); s_settings_storage_ctx.mode = NULL;
        if (state == USB_STORAGE_ERROR) lv_toast_show(usb_storage_error(), 5000);
        return;
    }
    if (state == s_settings_storage_ctx.mode_state && host == s_settings_storage_ctx.mode_host) return;
    s_settings_storage_ctx.mode_state = state; s_settings_storage_ctx.mode_host = host;
    lv_obj_add_state(s_settings_storage_ctx.mode_switch, LV_STATE_CHECKED);
    lv_obj_add_state(s_settings_storage_ctx.mode_switch, LV_STATE_DISABLED);
    if (state == USB_STORAGE_ACTIVE) {
        lv_label_set_text(s_settings_storage_ctx.mode_title, "USB drive active");
        lv_label_set_text(s_settings_storage_ctx.mode_hint, host
            ? "The computer can read and write the SD card.\n\nSD-based apps are unavailable. Eject the disk on the computer before turning this switch off. The device will then restart."
            : "Waiting for the computer to recognize the SD card.\n\nUse a USB data cable. Turning this switch off will restart the device.");
        lv_obj_remove_state(s_settings_storage_ctx.mode_switch, LV_STATE_DISABLED);
    } else if (state == USB_STORAGE_ENTERING) {
        lv_label_set_text(s_settings_storage_ctx.mode_title, "Preparing USB drive...");
        lv_label_set_text(s_settings_storage_ctx.mode_hint, "Stopping playback and waiting for SD operations to finish.");
    } else if (state == USB_STORAGE_STOPPING) {
        lv_label_set_text(s_settings_storage_ctx.mode_title, "Finishing USB writes...");
        lv_label_set_text(s_settings_storage_ctx.mode_hint, "The device will restart when the SD card is released.");
    } else {
        lv_label_set_text(s_settings_storage_ctx.mode_title, "SD card unavailable");
        lv_label_set_text(s_settings_storage_ctx.mode_hint, usb_storage_error());
        lv_obj_add_flag(s_settings_storage_ctx.mode_switch, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_settings_storage_ctx.recover, LV_OBJ_FLAG_HIDDEN);
    }
}
static void begin_usb(lv_event_t *e)
{
    (void)e;
    close_confirmation();
    if (!create_mode()) { lv_toast_show("Cannot create USB drive controls", 5000); return; }
    if (!s_settings_storage_ctx.mode_timer) s_settings_storage_ctx.mode_timer = lv_timer_create(refresh_mode, 200, NULL);
    if (!s_settings_storage_ctx.mode_timer) {
        lv_obj_delete(s_settings_storage_ctx.mode); s_settings_storage_ctx.mode = NULL;
        lv_toast_show("Cannot create USB drive controls", 5000);
        return;
    }
    if (usb_storage_enable() != ESP_OK) {
        lv_obj_delete(s_settings_storage_ctx.mode); s_settings_storage_ctx.mode = NULL;
        lv_toast_show(usb_storage_error()[0] ? usb_storage_error() : "USB drive unavailable. Check cable and SD card.", 5000);
        return;
    }
    refresh_mode(NULL);
}
static void toggle_usb(lv_event_t *e)
{
    lv_obj_remove_state(lv_event_get_target(e), LV_STATE_CHECKED);
    lv_obj_t *body = confirmation("Use SD card as USB drive?",
        "Save your work first.\n\nPlayback will stop. SD-based apps, progress and settings will be unavailable while the computer owns the card.\n\n"
        "Eject the disk on your computer before switching off or unplugging. Ending USB mode restarts the device to reload your files.");
    if (!body) return;
    action_button(body, "Enable USB drive", true, begin_usb);
    action_button(body, "Cancel", false, cancel_confirmation);
}
static void refresh_usb_section(lv_timer_t *timer)
{
    storage_usb_view_t *ctx = lv_timer_get_user_data(timer);
    usb_storage_state_t state = usb_storage_state();
    if (usb_storage_connected()) lv_obj_remove_flag(ctx->section, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(ctx->section, LV_OBJ_FLAG_HIDDEN);
    bool blocked = sd_access_guard_is_blocked();
    if (blocked) lv_obj_add_state(ctx->sw, LV_STATE_CHECKED);
    else lv_obj_remove_state(ctx->sw, LV_STATE_CHECKED);
    if (blocked || !fs_control_is_mounted()) lv_obj_add_state(ctx->sw, LV_STATE_DISABLED);
    else lv_obj_remove_state(ctx->sw, LV_STATE_DISABLED);
    const char *hint = state == USB_STORAGE_ERROR ? usb_storage_error()
        : "Share the SD card with your computer. Playback and SD-based apps will stop until the device restarts.";
    if (strcmp(lv_label_get_text(ctx->hint), hint)) lv_label_set_text(ctx->hint, hint);
    if (state != ctx->shown_state) {
        ctx->shown_state = state;
        refresh_storage(ctx->capacity, ctx->bar);
    }
}
static void delete_usb_view(lv_event_t *e)
{
    storage_usb_view_t *ctx = lv_event_get_user_data(e);
    lv_timer_delete(ctx->timer);
    if (!sd_access_guard_is_blocked()) close_confirmation();
    free(ctx);
}
static void add_usb_section(lv_obj_t *screen, lv_obj_t *cont, lv_obj_t *label, lv_obj_t *bar)
{
    storage_usb_view_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return;
    ctx->capacity = label; ctx->bar = bar; ctx->shown_state = (usb_storage_state_t)-1;
    ctx->section = lv_obj_create(cont);
    lv_obj_remove_style_all(ctx->section);
    lv_obj_set_size(ctx->section, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(ctx->section, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ctx->section, 12, 0);
    lv_obj_t *row = lv_obj_create(ctx->section);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *title = lv_label_create(row); lv_label_set_text(title, "USB drive");
    ctx->sw = lv_switch_create(row); ui_style_set_switch(ctx->sw);
    lv_obj_add_event_cb(ctx->sw, toggle_usb, LV_EVENT_VALUE_CHANGED, NULL);
    ctx->hint = lv_label_create(ctx->section);
    lv_obj_set_width(ctx->hint, LV_PCT(100));
    lv_label_set_long_mode(ctx->hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(ctx->hint, LV_FONT_SMALL, 0);
    ctx->timer = lv_timer_create(refresh_usb_section, 200, ctx);
    if (!ctx->timer) { lv_obj_delete(ctx->section); free(ctx); return; }
    lv_obj_add_event_cb(screen, delete_usb_view, LV_EVENT_DELETE, ctx);
    refresh_usb_section(ctx->timer);
}

static lv_obj_t *build_storage_page(struct SettingsApp *app, void *user_data) {
    (void)user_data;
    Page page = lv_page_create("Storage", true,
                               page_navigator_navigate_back, &app->view->page_nav);
    lv_obj_t *cont = page.container;

    lv_obj_t *row = lv_obj_create(cont);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_margin_left(row, 12, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);

    lv_obj_t *title = lv_label_create(row);
    lv_label_set_text(title, "SD card");

    lv_obj_t *label = lv_label_create(row);

    lv_obj_t *bar = lv_bar_create(row);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_bar_set_range(bar, 0, 100);
    lv_obj_set_user_data(bar, label);
    refresh_storage(label, bar);

    add_usb_section(page.screen, cont, label, bar);
    lv_floating_button_create_image(cont, &refresh, on_refresh, bar);

    return page.screen;
}

void settings_view_storage_init_registry(SettingsApp *app) {
    PAGE_REGISTE(app, PAGE_STORAGE, build_storage_page);
}
