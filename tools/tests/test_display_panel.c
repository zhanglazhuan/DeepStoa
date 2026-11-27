#include "display_panel.h"
#include "Display_EPD_W21.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t ram[2][DISPLAY_PLANE_BYTES], shown[DISPLAY_PLANE_BYTES];
static uint8_t working[DISPLAY_PLANE_BYTES], target[DISPLAY_PLANE_BYTES], gray[DISPLAY_PLANE_BYTES];
static unsigned writes, updates, baselines, resets, waits, fail_wait;
static bool fail_spi, gray_shown, asleep;
static int error;
void epd_transaction_begin(void) { error = 0; }
int epd_transaction_error(void) { return error; }
void epd_gpio_config(void) { }
bool epd_wait_ready(void) {
    if (++waits == fail_wait || asleep) { error = 0x107; return false; }
    return true;
}
void EPD_HW_Init(void) {
    ++resets; ++writes; asleep=false;
    memset(ram,0xa5,sizeof(ram)); /* Reset may destroy controller RAM, not image. */
}
void EPD_HW_Init_Fast(void) { EPD_HW_Init(); }
void EPD_HW_Init_4G(void) { EPD_HW_Init(); }
void EPD_WhiteScreen_ALL(const unsigned char *data) {
    ++writes; ++updates; gray_shown=false;
    memcpy(ram[0],data,DISPLAY_PLANE_BYTES); memcpy(shown,data,DISPLAY_PLANE_BYTES);
}
void EPD_WhiteScreen_ALL_Fast(const unsigned char *data) { EPD_WhiteScreen_ALL(data); }
void EPD_Dis_PartAll_Async(const unsigned char *data) { EPD_WhiteScreen_ALL(data); }
void EPD_Sync_Base_Map(const unsigned char *data) {
    /* Baseline must describe what is NOW visible, not other future windows. */
    assert(!gray_shown && !memcmp(data,shown,DISPLAY_PLANE_BYTES));
    ++writes; ++baselines;
    memcpy(ram[0],data,DISPLAY_PLANE_BYTES); memcpy(ram[1],data,DISPLAY_PLANE_BYTES);
}
void EPD_Dis_Part_Window_Activate(void) { ++writes; }
void EPD_Dis_Part_Window_Async(unsigned xs,unsigned ys,unsigned xe,unsigned ye,
                                const unsigned char *data,unsigned stride) {
    assert(stride==DISPLAY_PANEL_STRIDE && !asleep);
    ++writes; ++updates;
    if(fail_spi) { error=0x105; return; }
    epd_refresh_rect_t window={(int)ys,(int)xs,(int)ye,(int)xe};
    display_frame_apply_window(ram[0],data,&window);
    display_frame_apply_window(shown,ram[0],&window);
}
void EPD_Update_4Gray_WithBuffers(const uint8_t *a,const uint8_t *b) {
    ++writes; ++updates; gray_shown=true;
    memcpy(ram[0],a,DISPLAY_PLANE_BYTES); memcpy(ram[1],b,DISPLAY_PLANE_BYTES);
}
void EPD_DeepSleep(void) { ++writes; asleep=true; }

static display_plan_t clean={.kind=DISPLAY_PLAN_CLEAN};
static display_plan_t windows={.kind=DISPLAY_PLAN_WINDOWS,.count=2,
    .windows={{0,0,479,39},{200,600,207,607}}};

typedef struct {
    bool inline_completion, fail_seed;
    display_error_t finish_error, sleep_error;
    unsigned starts, finishes, sleeps;
} recording_context_t;
static display_start_result_t recording_start(void *context,display_plan_kind_t kind,
    const epd_refresh_rect_t *window,const uint8_t *a,const uint8_t *b) {
    recording_context_t *record=context; ++record->starts;
    display_start_result_t result=display_gdem0397t81p_driver.ops.start(NULL,kind,window,a,b);
    if(record->inline_completion && result.state==DISPLAY_START_PENDING) {
        result.error=display_gdem0397t81p_driver.ops.finish(NULL);
        result.state=result.error==DISPLAY_ERROR_NONE?DISPLAY_START_COMPLETE:DISPLAY_START_ERROR;
    }
    return result;
}
static display_error_t recording_finish(void *context) {
    recording_context_t *record=context; ++record->finishes;
    return record->finish_error?record->finish_error:display_gdem0397t81p_driver.ops.finish(NULL);
}
static display_error_t recording_seed(void *context,const uint8_t *frame) {
    recording_context_t *record=context;
    return record->fail_seed?DISPLAY_ERROR_IO:display_gdem0397t81p_driver.ops.seed_previous(NULL,frame);
}

static display_error_t recording_sleep(void *context) {
    recording_context_t *record=context; ++record->sleeps;
    return record->sleep_error?record->sleep_error:display_gdem0397t81p_driver.ops.sleep(NULL);
}

static void sleep_after_lifecycle(void) {
    display_panel_t panel;
    display_panel_driver_t driver=display_gdem0397t81p_driver;
    recording_context_t context={0};
    driver.ops.start=recording_start; driver.ops.finish=recording_finish;
    driver.ops.seed_previous=recording_seed; driver.ops.sleep=recording_sleep;
    display_panel_config_t config={.name="sleep-test",.panel_name="test-panel",
        .driver=&driver,.driver_context=&context,.enable_windows=true};
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(display_panel_present(&panel,&clean,target,NULL));
    unsigned old_baselines=baselines;
    display_plan_t fast_sleep={.kind=DISPLAY_PLAN_FAST,.sleep_after=true};
    assert(display_panel_present(&panel,&fast_sleep,target,NULL));
    assert(panel.state==DISPLAY_PANEL_SLEEPING && asleep && context.sleeps==1);
    assert(baselines==old_baselines+1 && display_panel_committed(&panel));
    assert(!memcmp(shown,target,sizeof(target)));

    /* Sleeping BUSY rejects waits: reset and absolute CLEAN must precede any
     * partial operation, including a status-only update after deep sleep. */
    unsigned old_resets=resets;
    target[16*100+1]^=0x80;
    assert(display_panel_present(&panel,&windows,target,NULL));
    assert(panel.transaction.kind==DISPLAY_PLAN_CLEAN && resets==old_resets+1);
    assert(!asleep && panel.state==DISPLAY_PANEL_MONO && context.sleeps==1);

    display_plan_t window_sleep=windows; window_sleep.sleep_after=true;
    unsigned old_finishes=context.finishes;
    old_baselines=baselines;
    assert(display_panel_start(&panel,&window_sleep,target,NULL)==DISPLAY_START_PENDING);
    assert(!asleep && context.sleeps==1 && baselines==old_baselines);
    assert(display_panel_finish(&panel));
    assert(asleep && context.sleeps==2 && context.finishes==old_finishes+2);
    assert(baselines==old_baselines+2 && display_panel_committed(&panel));
    unsigned old_writes=writes;
    assert(display_panel_finish(&panel) && writes==old_writes); /* Never sleep twice. */

    assert(display_panel_present(&panel,&clean,target,NULL));
    context.finish_error=DISPLAY_ERROR_BUSY_TIMEOUT;
    assert(display_panel_start(&panel,&window_sleep,target,NULL)==DISPLAY_START_PENDING);
    assert(!display_panel_finish(&panel) && context.sleeps==2 && !asleep);
    context.finish_error=DISPLAY_ERROR_NONE;
    assert(display_panel_present(&panel,&clean,target,NULL));
    context.fail_seed=true;
    assert(!display_panel_present(&panel,&fast_sleep,target,NULL));
    assert(context.sleeps==2 && panel.phase==DISPLAY_PHASE_BASELINE);
    context.fail_seed=false;
    assert(display_panel_present(&panel,&clean,target,NULL));
    context.sleep_error=DISPLAY_ERROR_IO;
    assert(!display_panel_present(&panel,&fast_sleep,target,NULL));
    assert(panel.error==DISPLAY_ERROR_IO && panel.phase==DISPLAY_PHASE_SLEEP);
    assert(!display_panel_committed(&panel) && panel.state==DISPLAY_PANEL_FAULT);
    context.sleep_error=DISPLAY_ERROR_NONE;
    assert(display_panel_present(&panel,&clean,target,NULL));
    unsigned old_updates=updates;
    assert(display_panel_present(&panel,&(display_plan_t){.kind=DISPLAY_PLAN_NONE,.sleep_after=true},NULL,NULL));
    assert(asleep && updates==old_updates && display_panel_committed(&panel));
    assert(display_panel_present(&panel,&clean,target,NULL));
}

static void configuration_and_lifecycle(void) {
    display_panel_t panel;
    display_panel_driver_t driver=display_gdem0397t81p_driver;
    recording_context_t context={0};
    driver.capabilities.driver_name="recording-driver";
    driver.capabilities.controller_name="test-controller";
    driver.ops.start=recording_start; driver.ops.finish=recording_finish; driver.ops.seed_previous=recording_seed;
    display_panel_config_t config={.name="test-board",.panel_name="test-panel",
        .driver=&driver,.driver_context=&context,.enable_windows=true};
    assert(display_panel_open_with_config(&panel,working,&config));
    display_panel_info_t info;
    assert(display_panel_get_info(&panel,&info));
    assert(!strcmp(info.capabilities.controller_name,"test-controller"));
    assert(!strcmp(info.profile_name,"test-board") && info.windows_enabled && !info.windows_qualified);
    assert(display_panel_present(&panel,&windows,target,NULL));
    assert(panel.transaction.kind==DISPLAY_PLAN_CLEAN); /* First paint cannot be differential. */
    assert(display_panel_committed(&panel));

    unsigned old_baselines=baselines, old_writes=writes;
    target[8*100]^=0x80;
    display_plan_t one={.kind=DISPLAY_PLAN_WINDOWS,.count=1,.windows={{0,0,479,39}}};
    assert(display_panel_start(&panel,&one,target,NULL)==DISPLAY_START_PENDING);
    assert(!display_panel_committed(&panel) && panel.active && panel.deferred);
    assert(baselines==old_baselines); /* BUSY model is idle, but finish still must run. */
    unsigned after_start=writes;
    assert(after_start>old_writes);
    assert(!display_panel_sleep(&panel) && panel.error==DISPLAY_ERROR_BUSY);
    assert(!display_panel_forget(&panel) && panel.active);
    assert(display_panel_start(&panel,&clean,target,NULL)==DISPLAY_START_ERROR);
    assert(writes==after_start && panel.transaction.kind==DISPLAY_PLAN_WINDOWS);
    assert(display_panel_finish(&panel) && context.finishes==1);
    assert(display_panel_committed(&panel) && baselines==old_baselines+1);
    assert(display_panel_finish(&panel)); assert(context.finishes==1); /* Idempotent drain. */

    context.fail_seed=true; target[8*100]^=0x80;
    assert(display_panel_start(&panel,&one,target,NULL)==DISPLAY_START_PENDING);
    assert(!display_panel_finish(&panel));
    assert(panel.error==DISPLAY_ERROR_IO && panel.phase==DISPLAY_PHASE_BASELINE);
    assert(!display_panel_committed(&panel));
    context.fail_seed=false; assert(display_panel_present(&panel,&clean,target,NULL));
    context.finish_error=DISPLAY_ERROR_BUSY_TIMEOUT;
    assert(display_panel_start(&panel,&one,target,NULL)==DISPLAY_START_PENDING);
    assert(!display_panel_finish(&panel));
    assert(panel.error==DISPLAY_ERROR_BUSY_TIMEOUT && panel.phase==DISPLAY_PHASE_FINISH);
    context.finish_error=DISPLAY_ERROR_NONE;
    assert(display_panel_present(&panel,&clean,target,NULL));

    /* Blocking and deferred drivers obey the same transaction facade. */
    context.inline_completion=true; driver.capabilities.deferred_modes=0;
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(display_panel_present(&panel,&clean,target,NULL));
    unsigned old_finishes=context.finishes;
    assert(display_panel_start(&panel,&one,target,NULL)==DISPLAY_START_COMPLETE);
    assert(display_panel_committed(&panel) && context.finishes==old_finishes);
    /* A backend returning PENDING without declaring it is drained and faults. */
    context.inline_completion=false;
    assert(display_panel_start(&panel,&one,target,NULL)==DISPLAY_START_ERROR);
    assert(panel.error==DISPLAY_ERROR_IO && context.finishes==old_finishes+1);
    driver.capabilities.deferred_modes=display_gdem0397t81p_driver.capabilities.deferred_modes;

    config.require_qualified_windows=true;
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(!display_panel_windows_allowed(&panel));
    assert(display_panel_present(&panel,&clean,target,NULL));
    unsigned before_updates=updates;
    assert(display_panel_present(&panel,&windows,target,NULL));
    assert(updates==before_updates+1); /* Unqualified windows become whole frame. */
    config.windows_qualified=true;
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(display_panel_windows_allowed(&panel));
    assert(display_panel_present(&panel,&clean,target,NULL));

    driver.capabilities.absolute_gray=false; driver.capabilities.gray_levels=2;
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(display_panel_present(&panel,&clean,target,NULL));
    unsigned before=writes;
    assert(!display_panel_present(&panel,&(display_plan_t){.kind=DISPLAY_PLAN_GRAY},target,gray));
    assert(panel.error==DISPLAY_ERROR_UNSUPPORTED && writes==before && display_panel_committed(&panel));
    assert(!display_error_retryable(panel.error));
    display_plan_t invalid=one; invalid.windows[0].x2=480;
    assert(!display_panel_present(&panel,&invalid,target,NULL));
    assert(panel.error==DISPLAY_ERROR_INVALID_REQUEST && writes==before);

    driver.capabilities.fast_full=false;
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(display_panel_present(&panel,&clean,target,NULL));
    assert(display_panel_present(&panel,&(display_plan_t){.kind=DISPLAY_PLAN_FAST},target,NULL));
    assert(panel.transaction.kind==DISPLAY_PLAN_CLEAN);
    driver.capabilities.absolute_gray=true; driver.capabilities.gray_levels=4;
    assert(display_panel_open_with_config(&panel,working,&config));
    assert(display_panel_present(&panel,&clean,target,NULL));
    assert(display_panel_present(&panel,&(display_plan_t){.kind=DISPLAY_PLAN_GRAY},target,gray));
    before_updates=updates;
    assert(display_panel_present(&panel,&windows,target,NULL));
    assert(panel.transaction.kind==DISPLAY_PLAN_CLEAN && updates==before_updates+1);
    driver.capabilities.width=800;
    before=writes;
    assert(!display_panel_open_with_config(&panel,working,&config));
    assert(panel.error==DISPLAY_ERROR_INVALID_REQUEST && writes==before);
}

int main(void) {
    display_panel_t panel;
    memset(target,0x5a,sizeof(target));
    display_panel_open(&panel,working);
    assert(display_panel_present(&panel,&clean,target,NULL));
    assert(panel.state==DISPLAY_PANEL_MONO && updates==1 && baselines==1);
    target[10*100+1]^=0x80;
    target[200*100+600/8]^=0x40;
    assert(display_panel_present(&panel,&windows,target,NULL));
    assert(updates==3 && baselines==3 && !memcmp(shown,target,sizeof(target)));
    assert(!memcmp(ram[0],ram[1],DISPLAY_PLANE_BYTES));

    unsigned before=writes;
    fail_wait=waits+1;
    assert(!display_panel_present(&panel,&windows,target,NULL));
    assert(panel.state==DISPLAY_PANEL_FAULT && writes==before); /* No traffic after BUSY failure. */
    fail_wait=0;
    assert(display_panel_present(&panel,&clean,target,NULL));
    fail_spi=true;
    assert(!display_panel_present(&panel,&windows,target,NULL));
    assert(panel.state==DISPLAY_PANEL_FAULT);
    fail_spi=false;
    assert(display_panel_present(&panel,&clean,target,NULL));

    display_plan_t fast={.kind=DISPLAY_PLAN_FAST};
    assert(display_panel_present(&panel,&fast,target,NULL));
    assert(panel.state==DISPLAY_PANEL_FAST_MONO);
    before=resets;
    assert(display_panel_present(&panel,&windows,target,NULL));
    assert(resets==before+1 && panel.state==DISPLAY_PANEL_MONO);

    memset(gray,0xc3,sizeof(gray));
    display_plan_t grayscale={.kind=DISPLAY_PLAN_GRAY};
    before=baselines;
    assert(display_panel_present(&panel,&grayscale,target,gray));
    assert(panel.state==DISPLAY_PANEL_GRAY && baselines==before);
    assert(!memcmp(ram[1],gray,sizeof(gray)));
    assert(display_panel_present(&panel,&clean,target,NULL));
    assert(panel.state==DISPLAY_PANEL_MONO);
    assert(display_panel_sleep(&panel) && asleep);
    before=waits;
    /* Wake must reset first: BUSY can remain high throughout deep sleep. */
    assert(display_panel_present(&panel,&clean,target,NULL));
    assert(waits>before && !asleep && panel.state==DISPLAY_PANEL_MONO);
    configuration_and_lifecycle();
    sleep_after_lifecycle();
    puts("PASS: injected driver/profile, qualification gates, split/inline completion, baseline commit, typed errors and lifecycle recovery");
}
