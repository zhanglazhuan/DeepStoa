#include "../view.h"
#include <stdlib.h>
#include "../app.h"
#include "../controller.h"
#include "../model.h"
#include "theme/lv_theme_hardcore.h"
#include "theme/lv_ui_style_guide.h"
#include "widgets/lv_page.h"
#include "widgets/lv_bottom_sheet.h"
#include "view_main.h"

enum { POMODORO_PAGE_MAIN = 1 };

typedef struct duration_editor duration_editor_t;
typedef struct {
    duration_editor_t *editor;
    unsigned field;
    int delta;
} duration_adjustment_t;

struct duration_editor {
    lv_bottom_sheet_t *sheet;
    PomodoroApp *app;
    unsigned minutes[2];
    lv_obj_t *values[2];
    lv_obj_t *error;
    duration_adjustment_t adjustments[4];
};

static lv_obj_t *sheet_button(lv_obj_t *parent, const char *text,
                              lv_event_cb_t callback, void *data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, LV_PCT(100), EPOS_BOTTOM_BUTTON_HEIGHT);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_white(), 0);
    lv_obj_set_style_text_color(btn, lv_color_black(), 0);
    lv_obj_set_style_radius(btn, 0, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_side(btn, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(btn, lv_color_black(), 0);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED, data);
    return btn;
}

static void close_sheet(lv_event_t *event)
{
    lv_bottom_sheet_close(lv_event_get_user_data(event));
}

static void editor_deleted(lv_event_t *event)
{
    free(lv_event_get_user_data(event));
}

static void adjust_duration(lv_event_t *event)
{
    duration_adjustment_t *adjust = lv_event_get_user_data(event);
    duration_editor_t *editor = adjust->editor;
    int value = (int)editor->minutes[adjust->field] + adjust->delta;
    if (value < 1 || value > (int)POMODORO_MAX_MINUTES) return;
    unsigned previous = editor->minutes[adjust->field];
    editor->minutes[adjust->field] = (unsigned)value;
    if (!pomodoro_service_set_minutes(editor->minutes[0], editor->minutes[1])) {
        editor->minutes[adjust->field] = previous;
        lv_label_set_text(editor->error, "Unable to save. Please retry.");
        lv_obj_remove_flag(editor->error, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text_fmt(editor->values[adjust->field], "%u min", (unsigned)value);
    lv_obj_add_flag(editor->error, LV_OBJ_FLAG_HIDDEN);
    pomodoro_model_sync(editor->app->model);
    pomodoro_view_render(editor->app);
}

static void open_settings(lv_event_t *event)
{
    duration_editor_t *editor = calloc(1, sizeof(*editor));
    if (!editor) return;
    editor->sheet = lv_bottom_sheet_create(NULL);
    if (!editor->sheet) { free(editor); return; }
    editor->app = &g_pomodoro_app;
    editor->minutes[0] = pomodoro_service_focus_minutes();
    editor->minutes[1] = pomodoro_service_break_minutes();
    lv_obj_add_event_cb(editor->sheet->overlay, editor_deleted, LV_EVENT_DELETE, editor);
    lv_bottom_sheet_add_header(editor->sheet, "Settings");
    lv_obj_t *content = lv_bottom_sheet_get_content(editor->sheet);
    lv_obj_set_scroll_dir(content, LV_DIR_VER);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, 12, 0);
    const char *names[] = {"Focus duration", "Break duration"};
    for (unsigned i = 0; i < 2; ++i) {
        lv_obj_t *name = lv_label_create(content);
        lv_label_set_text(name, names[i]);
        lv_obj_t *row = lv_obj_create(content);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), 54);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        for (unsigned j = 0; j < 2; ++j) {
            duration_adjustment_t *adjust = &editor->adjustments[i * 2 + j];
            *adjust = (duration_adjustment_t){editor, i, j ? 1 : -1};
            lv_obj_t *btn = sheet_button(row, j ? "+" : "-", adjust_duration, adjust);
            lv_obj_set_size(btn, 64, 54);
            // Holding a button adjusts longer durations without repeated taps.
            lv_obj_add_event_cb(btn, adjust_duration, LV_EVENT_LONG_PRESSED_REPEAT, adjust);
            if (j == 0) {
                editor->values[i] = lv_label_create(row);
                lv_label_set_text_fmt(editor->values[i], "%u min", editor->minutes[i]);
            }
        }
    }
    editor->error = lv_label_create(content);
    lv_label_set_text(editor->error, "");
    lv_obj_add_flag(editor->error, LV_OBJ_FLAG_HIDDEN);
    lv_bottom_sheet_close(lv_event_get_user_data(event));
}

static void open_menu(lv_event_t *event)
{
    (void)event;
    lv_bottom_sheet_t *sheet = lv_bottom_sheet_create(NULL);
    if (!sheet) return;
    lv_obj_t *content = lv_bottom_sheet_get_content(sheet);
    lv_obj_set_style_pad_all(content, 0, 0);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    sheet_button(content, "Settings", open_settings, sheet);
    sheet_button(content, "Cancel", close_sheet, sheet);
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t callback)
{
    lv_obj_t *obj = lv_button_create(parent);
    lv_obj_set_size(obj, 150, 54);
    lv_obj_set_style_radius(obj, 4, 0);
    lv_obj_set_style_text_font(obj, LV_FONT_SMALL, 0);
    lv_obj_add_event_cb(obj, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(obj);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return label;
}

void pomodoro_view_render(PomodoroApp *app)
{
    if (!app || !app->view || !app->model || !app->view->root) return;
    const char *status;
    const char *action;
    switch (app->model->state) {
    case POMODORO_RUNNING: status = app->model->is_break ? "Break" : "Focusing"; action = "Pause"; break;
    case POMODORO_PAUSED: status = app->model->is_break ? "Break paused" : "Focus paused"; action = "Resume"; break;
    case POMODORO_FINISHED:
        status = app->model->is_break ? "Break complete" : "Focus complete";
        action = app->model->is_break ? "Start focus" : "Start break";
        break;
    default: status = "Ready"; action = "Start"; break;
    }
    lv_label_set_text_fmt(app->view->time, "%02u:%02u",
                          (unsigned)(app->model->remaining_s / 60),
                          (unsigned)(app->model->remaining_s % 60));
    lv_label_set_text(app->view->state, status);
    lv_label_set_text(app->view->toggle_label, action);
    lv_obj_center(app->view->toggle_label);
}

static lv_obj_t *build_main_page(void *handle, void *user_data)
{
    (void)user_data;
    PomodoroApp *app = handle;
    Page page = lv_page_create("Pomodoro", false, NULL, NULL);
    lv_obj_t *menu = lv_label_create(page.header_right);
    lv_label_set_text(menu, LV_SYMBOL_BARS);
    lv_obj_center(menu);
    lv_obj_add_flag(menu, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(menu, 15);
    lv_obj_add_event_cb(menu, open_menu, LV_EVENT_CLICKED, app);
    PomodoroView *view = app->view;
    view->root = lv_obj_create(page.container);
    lv_obj_set_width(view->root, LV_PCT(100));
    lv_obj_set_flex_grow(view->root, 1);
    lv_obj_set_flex_flow(view->root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(view->root, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(view->root, 24, 0);

    view->time = lv_label_create(view->root);
    lv_obj_set_style_text_font(view->time, LV_FONT_LARGE, 0);
    view->state = lv_label_create(view->root);
    lv_obj_set_style_text_font(view->state, LV_FONT_NORMAL, 0);

    lv_obj_t *actions = lv_obj_create(view->root);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_height(actions, 72);
    lv_obj_set_style_border_width(actions, 0, 0);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(actions, 20, 0);
    view->toggle_label = button(actions, "Start", pomodoro_controller_toggle);
    lv_obj_t *reset_label = button(actions, "Reset", pomodoro_controller_reset);
    lv_obj_t *reset_btn = lv_obj_get_parent(reset_label);
    ui_style_set_btn_secondary(reset_btn);
    lv_obj_set_style_bg_color(reset_btn, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(reset_btn, LV_OPA_COVER, 0);
    pomodoro_view_render(app);
    return page.screen;
}

void pomodoro_view_main_init_registry(struct PomodoroApp *app)
{
    page_navigator_register_page(&app->view->page_nav,
                                 POMODORO_PAGE_MAIN, build_main_page);
}
