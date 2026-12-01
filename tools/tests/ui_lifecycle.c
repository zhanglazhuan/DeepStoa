#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "lvgl.h"
#include "lv_page.h"
#include "lv_tab.h"
#include "page_navigator.h"
#include "app_manager.h"

void test_audio_capture_lifecycle(void);
void test_mock_service_allocation_failure(void);

static page_navigator_t navigator;
static bool model_live, fail_builder, fail_app;
static unsigned children_deleted, starts, stops, contexts_destroyed;
static lv_obj_t *idle;
typedef struct { unsigned magic; bool child_deleted; } context_t;

static void child_deleted(lv_event_t *event)
{
    context_t *context = lv_event_get_user_data(event);
    assert(model_live && context->magic == 0x12345678 && !context->child_deleted);
    context->child_deleted = true;
    ++children_deleted;
}

static void destroy_context(void *value)
{
    context_t *context = value;
    assert(context->magic == 0x12345678 && context->child_deleted);
    ++contexts_destroyed;
    free(context);
}

static lv_obj_t *build(void *app, void *payload)
{
    (void)app; (void)payload;
    if (fail_builder) return NULL;
    Page page = lv_page_create("Ownership", false, NULL, NULL);
    context_t *context = calloc(1, sizeof(*context));
    assert(context);
    context->magic = 0x12345678;
    navigator.nav_ctx = context;
    static const char *names[] = {"First", "Second"};
    lv_tab_t *tab = lv_tab_create(page.container, names, 2, 40);
    assert(tab);
    lv_obj_t *child = lv_tab_add_page(tab);
    lv_obj_add_event_cb(child, child_deleted, LV_EVENT_DELETE, context);
    lv_tab_add_page(tab);
    lv_tab_finalize(tab);
    return page.screen;
}

static void show_home(void)
{
    Page home = lv_page_create("Home", false, NULL, NULL);
    lv_screen_load(home.screen);
}

static void start(lv_obj_t *root, lv_group_t *group)
{
    (void)root; (void)group;
    ++starts; model_live = true;
    if (fail_app) return;
    page_navigator_page_t *registry = calloc(3, sizeof(*registry));
    assert(registry);
    page_navigator_init(&navigator, registry, 3, NULL);
    page_navigator_register_page(&navigator, 1, build);
    page_navigator_register_page(&navigator, 2, build);
    page_navigator_register_page(&navigator, 3, build);
    assert(page_navigator_navigate_to(&navigator, NULL, 1, NULL));
}

static void stop(void)
{
    assert(model_live && lv_screen_active() == idle);
    page_navigator_deinit(&navigator);
    assert(!navigator.nav_ctx && !navigator.registry);
    model_live = false;
    ++stops;
}

static void close_clicked(lv_event_t *event)
{
    app_manager_close();
    assert(model_live && lv_obj_is_valid(lv_event_get_target(event)));
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area; (void)pixels; lv_display_flush_ready(display);
}

static void step(void) { lv_tick_inc(10); lv_timer_handler(); }

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    lv_init();
    lv_display_t *display = lv_display_create(480, 800);
    static uint32_t pixels[480 * 20];
    lv_display_set_buffers(display, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    idle = lv_screen_active();
    assert(app_manager_init() == ESP_OK);
    assert(app_manager_init() == ESP_OK);
    static application_t application = {.name="Test", .start_func=start, .stop_func=stop};
    app_manager_add_application(&application);
    show_home();
    test_audio_capture_lifecycle();
    test_mock_service_allocation_failure();

    /* A context survives every child DELETE callback, then is freed once. */
    model_live = true;
    context_t *context = calloc(1, sizeof(*context));
    context->magic = 0x12345678;
    Page owned = lv_page_create("Direct", false, NULL, NULL);
    lv_obj_t *child = lv_obj_create(owned.container);
    lv_obj_add_event_cb(child, child_deleted, LV_EVENT_DELETE, context);
    lv_page_set_owner(owned.screen, &navigator, context, destroy_context);
    lv_page_delete_owned(&navigator);
    assert(contexts_destroyed == 1);
    model_live = false;

    size_t baseline = 0;
    for (unsigned cycle = 0; cycle < 105; ++cycle) {
        assert(app_manager_show(show_home, lv_screen_active(), NULL, "Test") == 0);
        assert(app_manager_show(show_home, lv_screen_active(), NULL, "Test") == -1);
        step();
        assert(model_live);
        fail_builder = true;
        page_navigator_navigate_push(&navigator, NULL, 2, NULL);
        assert(navigator.current_page == 1 && navigator.stack_top == -1);
        fail_builder = false;
        page_navigator_navigate_push(&navigator, NULL, 2, NULL);
        fail_builder = true;
        assert(!page_navigator_navigate_pop(&navigator, NULL));
        assert(navigator.current_page == 2 && navigator.stack_top == 0);
        fail_builder = false;
        for (unsigned i = 1; i < PAGE_NAVIGATOR_MAX_DEPTH; ++i) page_navigator_push(&navigator, 1);
        page_navigator_navigate_push(&navigator, NULL, 3, NULL);
        assert(navigator.current_page == 2 && navigator.stack_top == PAGE_NAVIGATOR_MAX_DEPTH - 1);
        navigator.stack_top = 0;
        assert(navigator.current_page == 2 && navigator.stack_top == 0);
        fail_builder = true;
        page_navigator_navigate_push(&navigator, NULL, 3, NULL);
        assert(navigator.current_page == 2 && navigator.stack_top == 0);
        assert(!page_navigator_navigate_pop(&navigator, NULL));
        assert(navigator.current_page == 2 && navigator.stack_top == 0);
        fail_builder = false;
        assert(page_navigator_navigate_pop(&navigator, NULL));
        assert(navigator.current_page == 1 && navigator.stack_top == -1);
        /* Close before queued page deletes run: all retired screens must drain. */
        unsigned previous = stops;
        lv_obj_t *button = lv_button_create(lv_screen_active());
        lv_obj_add_event_cb(button, close_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
        assert(stops == previous && model_live);
        step(); step();
        assert(stops == previous + 1 && !model_live);
        lv_mem_monitor_t memory;
        lv_mem_monitor(&memory);
        assert(lv_mem_test() == LV_RESULT_OK);
        if (cycle == 4) baseline = memory.free_size;
        if (cycle > 4) assert(memory.free_size >= baseline);
    }
    assert(children_deleted == 1 + starts * 3);
    /* Failed startup leaves the original home screen for the manager to retire. */
    fail_app = true;
    assert(app_manager_show(show_home, lv_screen_active(), NULL, "Test") == 0);
    step(); app_manager_close(); step(); step();
    assert(!model_live);
    lv_mem_monitor_t after_failure;
    lv_mem_monitor(&after_failure);
    assert(after_failure.free_size >= baseline);
    /* Cancelling a queued launch must not run start_func afterwards. */
    unsigned previous = starts;
    assert(app_manager_show(show_home, lv_screen_active(), NULL, "Test") == 0);
    app_manager_delete();
    step();
    assert(starts == previous);
    printf("PASS: real LVGL, 105 app cycles, bounded heap, context/child destruction order, retired page drain, transactional navigation and deferred close\n");
    return 0;
}
