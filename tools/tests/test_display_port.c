/* Include the actual LVGL port; RTOS/LVGL boundaries are mocked by the runner. */
#include "../../system/controller/display_control.c"
#include <assert.h>
#include <stdio.h>

static uint8_t buffers[DISPLAY_FRAME_BUFFERS][DISPLAY_PLANE_BYTES];
static lv_display_t display;
static lv_obj_t screen;
static bool last;
static unsigned ready_count, notifications, invalidations, errors;
static int locked;
static TaskHandle_t current = (void *)1;

TaskHandle_t xTaskGetCurrentTaskHandle(void) { return current; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t timeout) {
    (void)semaphore; (void)timeout; assert(!locked); locked=1; return pdPASS;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore) {
    (void)semaphore; assert(locked); locked=0; return pdPASS;
}
void xTaskNotifyGive(TaskHandle_t task) { (void)task; ++notifications; }
bool lv_display_flush_is_last(lv_display_t *d) { assert(d==&display); return last; }
void lv_display_flush_ready(lv_display_t *d) { assert(d==&display && !locked); ++ready_count; }
lv_obj_t *lv_screen_active(void) { return &screen; }
void lv_obj_invalidate(lv_obj_t *object) { assert(object==&screen); ++invalidations; }
void mock_log(const char *tag,const char *format,...) { (void)tag; (void)format; ++errors; }

/* Unused lifecycle boundaries deliberately fail if this focused port test
 * accidentally starts a real task or touches panel hardware. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
void lv_tick_inc(unsigned ms) { assert(false); }
void *lv_event_get_param(lv_event_t *event) { assert(false); return NULL; }
unsigned ulTaskNotifyTake(BaseType_t clear,TickType_t timeout) { assert(false); return 0; }
void vTaskDelete(TaskHandle_t task) { assert(false); }
BaseType_t xTaskCreate(void (*f)(void *),const char *n,unsigned z,void *a,unsigned p,TaskHandle_t *t) { assert(false); return 0; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { assert(false); return NULL; }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { assert(false); return NULL; }
void vSemaphoreDelete(SemaphoreHandle_t semaphore) { assert(false); }
TimerHandle_t xTimerCreate(const char *n,TickType_t p,BaseType_t r,void *a,void (*f)(TimerHandle_t)) { assert(false); return NULL; }
BaseType_t xTimerStart(TimerHandle_t t,TickType_t wait) { assert(false); return 0; }
BaseType_t xTimerStop(TimerHandle_t t,TickType_t wait) { assert(false); return 0; }
BaseType_t xTimerDelete(TimerHandle_t t,TickType_t wait) { assert(false); return 0; }
void *heap_caps_aligned_alloc(size_t a,size_t b,unsigned c) { assert(false); return NULL; }
void heap_caps_free(void *p) { assert(false); }
int64_t esp_timer_get_time(void) { assert(false); return 0; }
lv_display_t *lv_display_create(unsigned w,unsigned h) { assert(false); return NULL; }
void lv_display_set_color_format(lv_display_t *d,int f) { assert(false); }
void lv_display_set_flush_cb(lv_display_t *d,void (*f)(lv_display_t *,const lv_area_t *,uint8_t *)) { assert(false); }
void lv_display_add_event_cb(lv_display_t *d,void (*f)(lv_event_t *),int e,void *a) { assert(false); }
void lv_display_set_buffers(lv_display_t *d,void *a,void *b,size_t n,int f) { assert(false); }
void lv_display_set_default(lv_display_t *d) { assert(false); }
void lv_display_delete(lv_display_t *d) { assert(false); }
void lv_display_set_resolution(lv_display_t *d,unsigned w,unsigned h) { assert(false); }
void display_panel_open(display_panel_t *p,uint8_t *b) { assert(false); }
bool display_panel_present(display_panel_t *p,const display_plan_t *j,const uint8_t *a,const uint8_t *b) { assert(false); return false; }
bool display_panel_sleep(display_panel_t *p) { assert(false); return false; }
bool display_panel_forget(display_panel_t *p) { assert(false); return false; }
bool display_panel_get_info(const display_panel_t *p,display_panel_info_t *i) { assert(false); return false; }
display_start_t display_panel_start(display_panel_t *p,const display_plan_t *j,const uint8_t *a,const uint8_t *b) { assert(false); return DISPLAY_START_ERROR; }
bool display_panel_finish(display_panel_t *p) { assert(false); return false; }
bool display_error_retryable(display_error_t e) { assert(false); return false; }
const char *display_error_name(display_error_t e) { assert(false); return "mock"; }
#pragma GCC diagnostic pop

static void initialize(void) {
    memset(&s,0,sizeof(s));
    s.display=&display; s.ui_task=current; s.mutex=(void *)2; s.worker=(void *)3;
    s.render_enabled=true; s.width=480; s.height=800; s.screen=&screen;
    s.panel_info.profile_name="test-board";
    s.panel_info.capabilities.driver_name="test-driver";
    s.panel_info.capabilities.absolute_gray=true;
    s.panel_info.capabilities.fast_full=true;
    uint8_t *planes[DISPLAY_FRAME_BUFFERS];
    for(unsigned i=0;i<DISPLAY_FRAME_BUFFERS;i++) planes[i]=buffers[i];
    display_scheduler_init(&s.frames,planes);
    ready_count=notifications=invalidations=errors=0;
}
static void chunk(int y, uint8_t value,bool final) {
    uint8_t pixels[8+60*100]; memset(pixels,value,sizeof(pixels));
    last=final;
    flush_cb(&display,&(lv_area_t){0,y,479,y+99},pixels);
}
int main(void) {
    initialize(); epd_display_request_clean();
    for(int y=0;y<700;y+=100) {
        chunk(y,0,false);
        assert(!display_scheduler_take(&s.frames));
        assert(s.next_quality==DISPLAY_CLEAN);
    }
    chunk(700,0,true);
    assert(ready_count==8 && notifications==1);
    assert(s.next_quality==DISPLAY_AUTO && display_scheduler_take(&s.frames));
    for(unsigned i=0;i<DISPLAY_PLANE_BYTES;i++) assert(s.frames.active[0][i]==0);
    display_scheduler_finish(&s.frames,true);

    /* While a NEW render is incomplete, the worker can only take the OLD
     * committed frame. LAST and notifications from earlier frames are harmless. */
    display_scheduler_submit(&s.frames,DISPLAY_MONO,DISPLAY_AUTO,NULL,0);
    chunk(0,0xff,false);
    assert(display_scheduler_take(&s.frames));
    for(unsigned i=0;i<DISPLAY_PLANE_BYTES;i++) assert(s.frames.active[0][i]==0);
    display_scheduler_finish(&s.frames,true);
    for(int y=100;y<800;y+=100) chunk(y,0xff,y==700);
    assert(display_scheduler_take(&s.frames));
    for(unsigned i=0;i<DISPLAY_PLANE_BYTES;i++) assert(s.frames.active[0][i]==0xff);
    display_scheduler_finish(&s.frames,true);

    /* A page hint must never discard a button or status change elsewhere. */
    epd_display_hint_region(&(lv_area_t){20,400,450,500});
    epd_display_set_status_area(&(lv_area_t){0,0,479,39});
    uint8_t label[8+8*8]; memset(label,0,sizeof(label));
    last=true; flush_cb(&display,&(lv_area_t){200,600,263,607},label);
    assert(display_scheduler_take(&s.frames));
    assert(s.frames.active[0][200*100+600/8]==0);
    display_scheduler_finish(&s.frames,true);

    unsigned before=invalidations;
    current=(void *)99; epd_display_request_clean();
    assert(invalidations==before && errors==1); /* No cross-thread LVGL access. */
    current=(void *)1;
    epd_display_control_sleep_ctrl(false); assert(s.power_dirty && s.requested_power==DISPLAY_STATE_SLEEPING);
    epd_display_control_sleep_ctrl(true); assert(s.power_dirty && s.requested_power==DISPLAY_STATE_AWAKE);

    display_scheduler_submit(&s.frames,DISPLAY_MONO,DISPLAY_AUTO,NULL,0);
    assert(s.frames.pending);
    epd_display_scene_changed(); assert(!s.frames.pending && !s.has_focus);
    s.render_enabled=false;
    unsigned sequence=s.frames.sequence;
    chunk(0,0,true); assert(s.frames.sequence==sequence);
    display_panel_info_t info;
    assert(epd_display_get_panel_info(&info) && !strcmp(info.profile_name,"test-board"));
    s.panel_info.capabilities.absolute_gray=false;
    s.gray_view=false;
    epd_display_enter_4gray_mode(); assert(!s.gray_view);
    epd_display_show_4gray_buffers(buffers[1],buffers[2]);
    assert(!s.gray_view && s.frames.sequence==sequence); /* Unsupported gray never reaches mailbox. */
    s.panel_info.capabilities.fast_full=false;
    epd_display_set_flush_mode(EPD_FLUSH_MODE_FAST);
    assert(s.next_quality==DISPLAY_CLEAN);

    initialize();
    before=invalidations;
    current=(void *)99; epd_display_request_fast_sleep();
    assert(!s.next_sleep_after && invalidations==before);
    current=(void *)1; epd_display_request_fast_sleep();
    assert(s.next_quality==DISPLAY_FAST && s.next_sleep_after);
    for(int y=0;y<700;y+=100) {
        chunk(y,0,false);
        assert(!s.frames.pending && s.next_sleep_after);
    }
    chunk(700,0,true);
    assert(!s.next_sleep_after && s.next_quality==DISPLAY_AUTO);
    assert(display_scheduler_take(&s.frames) && s.frames.active_info.sleep_after);
    display_scheduler_finish(&s.frames,true);
    chunk(0,0xff,true);
    assert(display_scheduler_take(&s.frames) && !s.frames.active_info.sleep_after);
    display_scheduler_finish(&s.frames,true);
    epd_display_request_fast_sleep();
    epd_display_scene_changed();
    assert(!s.next_sleep_after); /* Page exit cancels an unpublished sleep request. */
    s.panel_info.capabilities.fast_full=false;
    epd_display_request_fast_sleep();
    assert(s.next_quality==DISPLAY_CLEAN && s.next_sleep_after);
    puts("PASS: actual LVGL port waits for LAST, snapshots published frames only, preserves out-of-hint pixels, rejects cross-thread UI");
}
