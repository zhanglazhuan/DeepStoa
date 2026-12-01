#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_system.h"
#include "esp_log.h"

#include "lvgl.h"

#include "view.h"
#include "controller.h"
#include "app.h"

#include "pages/view_timer.h"
#include "./pages/view_task_form.h"
#include "./pages/view_settings.h"
#include "./pages/view_home.h"
#include "./pages/view_about.h"
#include "./pages/view_launch.h"

// 全局应用实例
extern TodoListApp g_todolist_app;

static const char *TAG = "todolist_view";

void todolist_view_init(TodoListApp* app) {
    app->view = (TodoListView*)malloc(sizeof(TodoListView));
    if (!app->view) {
        ESP_LOGE(TAG, "View memory allocation failed");
        return;
    }

    page_navigator_page_t *registry = malloc(sizeof(page_navigator_page_t) * TODOLIST_PAGE_ID_MAX);
    if (!registry) { free(app->view); app->view = NULL; return; }
    memset(registry, 0, sizeof(page_navigator_page_t) * TODOLIST_PAGE_ID_MAX);
    page_navigator_init(&app->view->page_nav, registry, TODOLIST_PAGE_ID_MAX, app);

    todolist_view_timer_init(app->view);
    
    // 注册子页面
    todolist_view_launch_init_registry(app);
    todolist_view_home_init_registry(app);
    todolist_view_task_form_init_registry(app);
    todolist_view_settings_init_registry(app);
    todolist_view_about_init_registry(app);
}

void todolist_view_deinit(TodoListApp* app) {
    if (app->view != NULL) {
        page_navigator_deinit(&app->view->page_nav);
        free(app->view);
        app->view = NULL;
    }
}
