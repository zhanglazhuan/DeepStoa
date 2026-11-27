#include <lvgl.h>
#include <string.h>
#include "controller_decks.h"
#include "../controller.h"
#include "../model.h"
#include "../view.h"
#include "../storage.h"


void anki_controller_on_deck_clicked(lv_event_t *e) {
    AnkiApp *app = lv_event_get_user_data(e);
    lv_obj_t *target = lv_event_get_target(e);
    int deck_idx = (int)(intptr_t)lv_obj_get_user_data(target);
    if (!app || !app->model || deck_idx < 0 ||
        deck_idx >= app->model->deck_count) return;

    app->model->active_deck_idx = deck_idx;
    app->model->active_card_idx = 0;
    app->model->is_showing_answer = false;
    anki_model_begin_study(app->model);
    
    if (!anki_storage_sync_meta(app->model)) return;

    int tree_cards = anki_model_get_tree_total_cards(app->model, deck_idx);
    if (tree_cards > 0) {
        PAGE_NAVIGATE_TO(app, PAGE_STUDY, NULL);
    }
}

// === 新增以下代码 ===
bool anki_controller_add_root_deck(AnkiApp *app, const char *name) {
    /* Names and hierarchy are controlled by SD folders. */
    return false;
}

bool anki_controller_add_sub_deck(AnkiApp *app, int parent_idx, const char *name) {
    /* Names and hierarchy are controlled by SD folders. */
    return false;
}

bool anki_controller_edit_deck(AnkiApp *app, int deck_idx, const char *name) {
    /* Names and hierarchy are controlled by SD folders. */
    return false;
}
