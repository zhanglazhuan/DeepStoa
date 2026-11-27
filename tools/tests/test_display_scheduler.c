#include "display_scheduler.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t storage[DISPLAY_FRAME_BUFFERS][DISPLAY_PLANE_BYTES];
static uint8_t simulated[DISPLAY_PLANE_BYTES];
static display_scheduler_t scheduler;

static void init(void)
{
    uint8_t *buffers[DISPLAY_FRAME_BUFFERS];
    for (unsigned i = 0; i < DISPLAY_FRAME_BUFFERS; ++i) buffers[i] = storage[i];
    display_scheduler_init(&scheduler, buffers);
}
static void commit(display_quality_t quality)
{
    display_scheduler_submit(&scheduler, DISPLAY_MONO, quality, NULL, 0);
}
static display_plan_t take(void)
{
    assert(display_scheduler_take(&scheduler));
    display_plan_t plan;
    display_scheduler_plan(&scheduler, true, &plan);
    return plan;
}
static void establish(void)
{
    init(); commit(DISPLAY_AUTO);
    assert(take().kind == DISPLAY_PLAN_CLEAN);
    display_scheduler_finish(&scheduler, true);
}
static void pixel(int x, int y)
{
    scheduler.render[x * DISPLAY_PANEL_STRIDE + y / 8] ^= (uint8_t)(1u << (7 - (y & 7)));
}
static void check_plan_image(const display_plan_t *plan)
{
    memcpy(simulated, scheduler.presented[0], DISPLAY_PLANE_BYTES);
    if (plan->kind == DISPLAY_PLAN_WINDOWS) {
        for (unsigned i = 0; i < plan->count; ++i) {
            const epd_refresh_rect_t *w = &plan->windows[i];
            assert(w->x1 >= 0 && w->y1 >= 0 && w->x2 < 480 && w->y2 < 800);
            assert(!(w->x1 & 7) && !(w->y1 & 7) && (w->x2 & 7) == 7 && (w->y2 & 7) == 7);
            display_frame_apply_window(simulated, scheduler.active[0], w);
        }
    } else if (plan->kind != DISPLAY_PLAN_NONE) memcpy(simulated, scheduler.active[0], DISPLAY_PLANE_BYTES);
    assert(!memcmp(simulated, scheduler.active[0], DISPLAY_PLANE_BYTES));
}

static void chunks_and_snapshot(void)
{
    init();
    uint8_t chunk[480 / 8 * 100]; memset(chunk, 0, sizeof(chunk));
    /* An unfinished 100-line chunk must never publish anything to hardware. */
    display_frame_write_i1(scheduler.render, 0, &(epd_refresh_rect_t){0,0,479,99}, chunk, 60);
    assert(!display_scheduler_take(&scheduler));
    for (int y = 100; y < 800; y += 100)
        display_frame_write_i1(scheduler.render, 0, &(epd_refresh_rect_t){0,y,479,y+99}, chunk, 60);
    commit(DISPLAY_AUTO);
    assert(take().kind == DISPLAY_PLAN_CLEAN);
    for (unsigned i = 0; i < DISPLAY_PLANE_BYTES; ++i) assert(scheduler.active[0][i] == 0);
    memset(scheduler.render, 0xff, DISPLAY_PLANE_BYTES);
    for (unsigned tick = 0; tick < 1000; ++tick) { pixel(80, 400); commit(DISPLAY_AUTO); }
    for (unsigned i = 0; i < DISPLAY_PLANE_BYTES; ++i) assert(scheduler.active[0][i] == 0);
    assert(scheduler.coalesced == 999);
    display_scheduler_finish(&scheduler, true);
    for (unsigned i = 0; i < DISPLAY_PLANE_BYTES; ++i) assert(scheduler.presented[0][i] == 0);
    display_plan_t plan = take(); check_plan_image(&plan);
    display_scheduler_finish(&scheduler, true);
    assert(!display_scheduler_take(&scheduler));
}

static void status_and_disjoint_updates(void)
{
    establish();
    const epd_refresh_rect_t status = {0,0,479,39};
    /* Deliberately complex glyphs: do not overflow tiles into a whole-page tick. */
    for (int x = 8; x < 100; x += 3) for (int y = 8; y < 32; y += 3) pixel(x, y);
    display_scheduler_submit(&scheduler, DISPLAY_MONO, DISPLAY_AUTO, &status, 1);
    display_plan_t plan = take();
    assert(plan.kind == DISPLAY_PLAN_WINDOWS && plan.count == 1);
    assert(!memcmp(&plan.windows[0], &status, sizeof(status)));
    check_plan_image(&plan); display_scheduler_finish(&scheduler, true);
    pixel(16, 16); pixel(200, 600); commit(DISPLAY_AUTO);
    plan = take();
    assert(plan.kind == DISPLAY_PLAN_WINDOWS && plan.count == 2);
    assert(plan.windows[0].y2 < plan.windows[1].y1);
    check_plan_image(&plan); display_scheduler_finish(&scheduler, true);
    commit(DISPLAY_AUTO); assert(take().kind == DISPLAY_PLAN_NONE);
    display_scheduler_finish(&scheduler, true);
    pixel(1,1); commit(DISPLAY_AUTO); assert(display_scheduler_take(&scheduler));
    display_scheduler_plan(&scheduler, false, &plan); assert(plan.kind == DISPLAY_PLAN_WHOLE);
    display_scheduler_finish(&scheduler, true);
}

static void barriers_scenes_and_faults(void)
{
    establish(); pixel(100,100); commit(DISPLAY_CLEAN);
    pixel(10,10); commit(DISPLAY_AUTO);
    assert(take().kind == DISPLAY_PLAN_CLEAN); /* Pending clean survived clock. */
    pixel(11,11); commit(DISPLAY_AUTO);
    display_scheduler_finish(&scheduler, true);
    assert(take().kind == DISPLAY_PLAN_WINDOWS); /* FULL is never sticky. */
    uint32_t old_scene = scheduler.active_info.scene;
    display_scheduler_new_scene(&scheduler);
    pixel(400,700); commit(DISPLAY_AUTO);
    display_scheduler_finish(&scheduler, true);
    assert(scheduler.presented_info.scene == old_scene);
    assert(take().kind == DISPLAY_PLAN_WHOLE);
    display_scheduler_finish(&scheduler, false);
    assert(!scheduler.presented_valid && !scheduler.faulted);
    assert(take().kind == DISPLAY_PLAN_CLEAN);
    display_scheduler_finish(&scheduler, false);
    assert(scheduler.faulted && !display_scheduler_take(&scheduler));
    for (unsigned i = 0; i < 60; ++i) { commit(DISPLAY_AUTO); assert(!display_scheduler_take(&scheduler)); }
    display_scheduler_retry(&scheduler);
    assert(take().kind == DISPLAY_PLAN_CLEAN);
    display_scheduler_finish(&scheduler, true);
    assert(!scheduler.faulted && scheduler.presented_valid && !scheduler.failures);
    commit(DISPLAY_AUTO); display_scheduler_new_scene(&scheduler);
    assert(!display_scheduler_take(&scheduler)); /* Obsolete pending scene canceled. */
    establish(); pixel(16,16); commit(DISPLAY_AUTO); (void)take();
    uint32_t presented=scheduler.presented_info.sequence;
    display_scheduler_reject(&scheduler);
    assert(scheduler.presented_valid && scheduler.presented_info.sequence==presented);
    assert(scheduler.rejected==1 && !scheduler.pending && !scheduler.has_desired && !scheduler.faulted);
    commit(DISPLAY_AUTO); (void)take();
    pixel(24,24); commit(DISPLAY_AUTO);
    display_scheduler_reject(&scheduler);
    assert(scheduler.pending && scheduler.has_desired); /* Keep newer complete request. */
    display_plan_t plan=take(); check_plan_image(&plan); display_scheduler_finish(&scheduler,true);
}

static void gray_transitions(void)
{
    establish();
    memset(scheduler.desired[0], 0xaa, DISPLAY_PLANE_BYTES);
    memset(scheduler.desired[1], 0x55, DISPLAY_PLANE_BYTES);
    display_scheduler_submit(&scheduler, DISPLAY_GRAY, DISPLAY_AUTO, NULL, 0);
    assert(take().kind == DISPLAY_PLAN_GRAY); display_scheduler_finish(&scheduler, true);
    assert(scheduler.presented[0][0] == 0xaa && scheduler.presented[1][0] == 0x55);
    display_scheduler_submit(&scheduler, DISPLAY_GRAY, DISPLAY_AUTO, NULL, 0);
    assert(take().kind == DISPLAY_PLAN_NONE); display_scheduler_finish(&scheduler, true);
    commit(DISPLAY_AUTO); assert(take().kind == DISPLAY_PLAN_CLEAN);
    display_scheduler_finish(&scheduler, true);
}

static void orientations_and_coalescing(void)
{
    for (unsigned orientation = 0; orientation < 4; ++orientation) {
        establish();
        unsigned width = orientation & 1 ? 800 : 480;
        epd_refresh_rect_t logical = {0,0,(int)width-1,39}, physical;
        assert(display_map_area(orientation, &logical, &physical));
        uint8_t row[100]; memset(row,0,sizeof(row));
        for (int y=0;y<40;++y)
            display_frame_write_i1(scheduler.render,orientation,&(epd_refresh_rect_t){0,y,(int)width-1,y},row,width/8);
        display_scheduler_submit(&scheduler,DISPLAY_MONO,DISPLAY_AUTO,&physical,1);
        display_plan_t plan=take();
        assert(plan.kind==DISPLAY_PLAN_WINDOWS && plan.count==1);
        check_plan_image(&plan); display_scheduler_finish(&scheduler,true);
    }
    establish();
    uint32_t random = 7;
    for (unsigned iteration = 0; iteration < 500; ++iteration) {
        for (unsigned update = 0; update < 3; ++update) {
            random = random * 1664525u + 1013904223u;
            pixel((random >> 8) % 480, (random >> 18) % 800); commit(DISPLAY_AUTO);
        }
        display_plan_t plan=take(); check_plan_image(&plan);
        /* Render one newer tick while the immutable snapshot is in flight. */
        pixel(10,10); commit(DISPLAY_AUTO);
        display_scheduler_finish(&scheduler,true);
    }
    display_plan_t plan=take(); check_plan_image(&plan); display_scheduler_finish(&scheduler,true);
}

static void sleep_barrier(void)
{
    establish(); pixel(100,100);
    display_scheduler_submit_with_sleep(&scheduler,DISPLAY_MONO,DISPLAY_FAST,NULL,0,true);
    pixel(16,16); commit(DISPLAY_AUTO); /* A status tick cannot erase pending sleep/FAST. */
    display_plan_t plan=take();
    assert(plan.kind==DISPLAY_PLAN_FAST && plan.sleep_after);
    check_plan_image(&plan);
    pixel(24,24); commit(DISPLAY_AUTO); /* Sleep belongs only to the in-flight frame. */
    display_scheduler_finish(&scheduler,true);
    plan=take(); assert(!plan.sleep_after); check_plan_image(&plan);
    display_scheduler_finish(&scheduler,true);

    display_scheduler_submit_with_sleep(&scheduler,DISPLAY_MONO,DISPLAY_FAST,NULL,0,true);
    (void)take(); display_scheduler_finish(&scheduler,false);
    plan=take(); assert(plan.kind==DISPLAY_PLAN_CLEAN && plan.sleep_after);
    display_scheduler_finish(&scheduler,true);
    display_scheduler_submit_with_sleep(&scheduler,DISPLAY_MONO,DISPLAY_FAST,NULL,0,true);
    commit(DISPLAY_CLEAN); plan=take();
    assert(plan.kind==DISPLAY_PLAN_CLEAN && plan.sleep_after); /* CLEAN priority survives. */
    display_scheduler_finish(&scheduler,true);
    display_scheduler_submit_with_sleep(&scheduler,DISPLAY_MONO,DISPLAY_FAST,NULL,0,true);
    display_scheduler_new_scene(&scheduler); commit(DISPLAY_AUTO);
    plan=take(); assert(!plan.sleep_after); display_scheduler_finish(&scheduler,true);
}

static void draw_border(int x1, int y1, int size, int thickness)
{
    for (int x=x1;x<x1+size;++x) for (int y=y1;y<y1+size;++y) {
        if (x-x1<thickness || x1+size-1-x<thickness ||
            y-y1<thickness || y1+size-1-y<thickness)
            scheduler.render[x*DISPLAY_PANEL_STRIDE+y/8] &= (uint8_t)~(1u<<(7-(y&7)));
    }
}

static void compact_widget_updates(void)
{
    const int origins[][2]={{25,145},{361,681}};
    for(unsigned i=0;i<2;++i) {
        establish();
        draw_border(origins[i][0],origins[i][1],100,1);
        commit(DISPLAY_AUTO); (void)take(); display_scheduler_finish(&scheduler,true);
        draw_border(origins[i][0],origins[i][1],100,3);
        commit(DISPLAY_AUTO);
        display_plan_t plan=take();
        /* An app icon changing 1px -> 3px must appear in one activation,
         * rather than drawing each edge through a separate waveform. */
        if(plan.kind!=DISPLAY_PLAN_WINDOWS || plan.count!=1)
            fprintf(stderr,"border update: kind=%d windows=%u (expected one window)\n",plan.kind,plan.count);
        assert(plan.kind==DISPLAY_PLAN_WINDOWS && plan.count==1);
        check_plan_image(&plan); display_scheduler_finish(&scheduler,true);
    }
    establish();
    /* Many small glyph strokes inside one widget should not overflow the
     * window list and accidentally trigger a whole-page update. */
    for(int x=25;x<150;x+=16) for(int y=145;y<250;y+=16) pixel(x,y);
    commit(DISPLAY_AUTO);
    display_plan_t plan=take();
    assert(plan.kind==DISPLAY_PLAN_WINDOWS && plan.count==1);
    check_plan_image(&plan); display_scheduler_finish(&scheduler,true);
}

static void automatic_timer_ranges(void)
{
    establish();
    draw_border(24,200,400,2);
    commit(DISPLAY_AUTO); (void)take(); display_scheduler_finish(&scheduler,true);

    /* Countdown strokes and a progress-bar edge change inside a static frame.
     * With no fixed hint, both changes must reach the panel while the unchanged
     * outer border stays outside the addressed windows. */
    pixel(200,260); pixel(207,270); pixel(90,440); pixel(91,447);
    commit(DISPLAY_AUTO);
    display_plan_t plan=take();
    assert(plan.kind==DISPLAY_PLAN_WINDOWS && plan.count>0);
    for(unsigned i=0;i<plan.count;++i) {
        assert(plan.windows[i].x1>25 && plan.windows[i].x2<422);
        assert(plan.windows[i].y1>201 && plan.windows[i].y2<598);
    }
    check_plan_image(&plan); display_scheduler_finish(&scheduler,true);

    /* Pause changes the caption/button as well as the final remaining time;
     * an automatic plan must retain those changes without a CLEAN barrier. */
    pixel(200,260); pixel(190,350); pixel(320,720);
    commit(DISPLAY_AUTO); plan=take();
    assert(plan.kind==DISPLAY_PLAN_WINDOWS && !plan.sleep_after);
    check_plan_image(&plan); display_scheduler_finish(&scheduler,true);
    commit(DISPLAY_AUTO); assert(take().kind==DISPLAY_PLAN_NONE);
    display_scheduler_finish(&scheduler,true);
}

int main(void)
{
    chunks_and_snapshot(); status_and_disjoint_updates();
    barriers_scenes_and_faults(); gray_transitions(); orientations_and_coalescing();
    sleep_barrier();
    compact_widget_updates();
    automatic_timer_ranges();
    puts("PASS: complete frames, immutable snapshots, bounded coalescing, status isolation, scene/clean barriers, faults, gray and rotation");
}
