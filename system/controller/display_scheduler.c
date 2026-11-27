#include "display_scheduler.h"
#include <string.h>

/* Each window costs a complete panel waveform and baseline synchronization.
 * For a compact widget, one enclosing window is cheaper than separate edges
 * or glyph strokes. Keep the added exposure bounded to 1/8 of the panel. */
#define COMPACT_WINDOW_MAX_PIXELS (DISPLAY_PANEL_WIDTH * DISPLAY_PANEL_HEIGHT / 8u)

void display_scheduler_init(display_scheduler_t *s, uint8_t *buffers[DISPLAY_FRAME_BUFFERS])
{
    memset(s, 0, sizeof(*s));
    s->render = buffers[0];
    s->desired[0] = buffers[1]; s->desired[1] = buffers[2];
    s->active[0] = buffers[3]; s->active[1] = buffers[4];
    s->presented[0] = buffers[5]; s->presented[1] = buffers[6];
    for (unsigned i = 0; i < DISPLAY_FRAME_BUFFERS; ++i)
        memset(buffers[i], 0xff, DISPLAY_PLANE_BYTES);
    s->scene = 1;
}

void display_scheduler_new_scene(display_scheduler_t *s)
{
    ++s->scene;
    s->pending = false;
    s->has_desired = false;
    /* Never cancel or mutate an already-running hardware snapshot. */
    memset(s->render, 0xff, DISPLAY_PLANE_BYTES);
}

void display_scheduler_submit(display_scheduler_t *s, display_format_t format,
                              display_quality_t quality,
                              const epd_refresh_rect_t *hints, unsigned hint_count)
{
    display_scheduler_submit_with_sleep(s, format, quality, hints, hint_count, false);
}

void display_scheduler_submit_with_sleep(display_scheduler_t *s, display_format_t format,
                              display_quality_t quality,
                              const epd_refresh_rect_t *hints, unsigned hint_count, bool sleep_after)
{
    /* Pending clean/sleep requirements survive a newer ordinary status tick. */
    if (s->pending) {
        ++s->coalesced;
        if (s->desired_info.quality == DISPLAY_CLEAN) quality = DISPLAY_CLEAN;
        else if (s->desired_info.sleep_after && s->desired_info.quality == DISPLAY_FAST &&
                 quality == DISPLAY_AUTO) quality = DISPLAY_FAST;
        sleep_after |= s->desired_info.sleep_after;
    }
    if (format == DISPLAY_MONO) memcpy(s->desired[0], s->render, DISPLAY_PLANE_BYTES);
    /* Gray callers fill both desired planes under the same owner lock. */
    s->desired_info = (display_frame_info_t) {
        .sequence = ++s->sequence, .scene = s->scene, .format = format,
        .quality = quality,
        .sleep_after = sleep_after,
        .hint_count = hint_count > DISPLAY_MAX_HINTS ? DISPLAY_MAX_HINTS : hint_count,
    };
    if (hints && s->desired_info.hint_count)
        memcpy(s->desired_info.hints, hints, s->desired_info.hint_count * sizeof(*hints));
    else s->desired_info.hint_count = 0;
    s->pending = s->has_desired = true;
}

bool display_scheduler_take(display_scheduler_t *s)
{
    if (!s->pending || s->in_flight || s->faulted) return false;
    s->active_info = s->desired_info;
    memcpy(s->active[0], s->desired[0], DISPLAY_PLANE_BYTES);
    if (s->active_info.format == DISPLAY_GRAY)
        memcpy(s->active[1], s->desired[1], DISPLAY_PLANE_BYTES);
    s->pending = false;
    s->in_flight = true;
    return true;
}

static bool add_window(display_plan_t *plan, epd_refresh_rect_t window)
{
    /* Merge vertically adjacent tile runs of identical width. */
    for (unsigned i = 0; i < plan->count; ++i) {
        epd_refresh_rect_t *previous = &plan->windows[i];
        if (previous->x1 == window.x1 && previous->x2 == window.x2 &&
            previous->y2 + 1 == window.y1) {
            previous->y2 = window.y2;
            return true;
        }
    }
    if (plan->count == DISPLAY_MAX_WINDOWS) return false;
    plan->windows[plan->count++] = window;
    return true;
}

void display_scheduler_plan(const display_scheduler_t *s, bool allow_windows, display_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    if (!s->in_flight) return;
    plan->sleep_after = s->active_info.sleep_after;
    if (s->active_info.format == DISPLAY_GRAY) {
        bool same = s->presented_valid && s->presented_info.format == DISPLAY_GRAY &&
                    s->active_info.scene == s->presented_info.scene &&
                    !memcmp(s->active[0], s->presented[0], DISPLAY_PLANE_BYTES) &&
                    !memcmp(s->active[1], s->presented[1], DISPLAY_PLANE_BYTES);
        plan->kind = same && s->active_info.quality == DISPLAY_AUTO ? DISPLAY_PLAN_NONE : DISPLAY_PLAN_GRAY;
        return;
    }
    if (!s->presented_valid || s->presented_info.format != DISPLAY_MONO ||
        s->active_info.quality == DISPLAY_CLEAN) {
        plan->kind = DISPLAY_PLAN_CLEAN;
        return;
    }
    bool changed = memcmp(s->active[0], s->presented[0], DISPLAY_PLANE_BYTES) != 0;
    bool new_scene = s->active_info.scene != s->presented_info.scene;
    if (!changed && !new_scene && s->active_info.quality == DISPLAY_AUTO) return;
    if (s->active_info.quality == DISPLAY_FAST) { plan->kind = DISPLAY_PLAN_FAST; return; }
    if (new_scene || !allow_windows) { plan->kind = DISPLAY_PLAN_WHOLE; return; }

    epd_refresh_rect_t bounds = {DISPLAY_PANEL_WIDTH, DISPLAY_PANEL_HEIGHT, -1, -1};
    for (int x = 0; x < DISPLAY_PANEL_WIDTH; ++x) {
        for (int byte = 0; byte < DISPLAY_PANEL_STRIDE; ++byte) {
            size_t offset = (size_t)x * DISPLAY_PANEL_STRIDE + byte;
            if (s->active[0][offset] == s->presented[0][offset]) continue;
            if (x < bounds.x1) bounds.x1 = x;
            if (x > bounds.x2) bounds.x2 = x;
            if (byte * 8 < bounds.y1) bounds.y1 = byte * 8;
            if (byte * 8 + 7 > bounds.y2) bounds.y2 = byte * 8 + 7;
        }
    }
    /* Resolve a status/widget-only change before tile-count fallback: complex
     * clock glyphs must never accidentally promote a minute tick to whole-page. */
    for (unsigned h = 0; h < s->active_info.hint_count; ++h) {
        epd_refresh_rect_t hint = s->active_info.hints[h];
        hint.x1 &= ~7; hint.y1 &= ~7; hint.x2 |= 7; hint.y2 |= 7;
        if (hint.x1 >= 0 && hint.y1 >= 0 && hint.x2 < DISPLAY_PANEL_WIDTH &&
            hint.y2 < DISPLAY_PANEL_HEIGHT && epd_refresh_rect_contains(&hint, &bounds)) {
            plan->kind = DISPLAY_PLAN_WINDOWS;
            plan->count = 1;
            plan->windows[0] = hint;
            return;
        }
    }

    bounds.x1 &= ~7; bounds.y1 &= ~7;
    bounds.x2 |= 7; bounds.y2 |= 7;
    uint32_t area = (uint32_t)(bounds.x2 - bounds.x1 + 1) * (uint32_t)(bounds.y2 - bounds.y1 + 1);
    if (area <= COMPACT_WINDOW_MAX_PIXELS) {
        plan->kind = DISPLAY_PLAN_WINDOWS;
        plan->count = 1;
        plan->windows[0] = bounds;
        return;
    }

    /* Compare the COMPLETE target against the last confirmed screen, not the
     * last UI invalidation. Coalescing can never lose a previously dirty area. */
    plan->kind = DISPLAY_PLAN_WINDOWS;
    for (int y = 0; y < DISPLAY_PANEL_HEIGHT; y += 8) {
        int run = -1;
        for (int x = 0; x <= DISPLAY_PANEL_WIDTH; x += 8) {
            bool dirty = false;
            if (x < DISPLAY_PANEL_WIDTH) {
                for (int k = 0; k < 8; ++k) {
                    size_t offset = (size_t)(x + k) * DISPLAY_PANEL_STRIDE + y / 8;
                    if (s->active[0][offset] != s->presented[0][offset]) { dirty = true; break; }
                }
            }
            if (dirty && run < 0) run = x;
            if (!dirty && run >= 0) {
                if (!add_window(plan, (epd_refresh_rect_t){run, y, x - 1, y + 7})) {
                    plan->kind = DISPLAY_PLAN_WHOLE;
                    plan->count = 0;
                    return;
                }
                run = -1;
            }
        }
    }
    if (!plan->count) { plan->kind = DISPLAY_PLAN_NONE; return; }

}

void display_scheduler_finish(display_scheduler_t *s, bool success)
{
    if (!s->in_flight) return;
    if (success) {
        memcpy(s->presented[0], s->active[0], DISPLAY_PLANE_BYTES);
        if (s->active_info.format == DISPLAY_GRAY)
            memcpy(s->presented[1], s->active[1], DISPLAY_PLANE_BYTES);
        s->presented_info = s->active_info;
        s->presented_valid = true;
        s->failures = 0;
    } else {
        s->presented_valid = false;
        if (++s->failures >= 2) s->faulted = true;
        /* Retry the newest COMPLETE frame, not a failed obsolete snapshot. */
        if (s->has_desired) {
            s->pending = true;
            s->desired_info.quality = DISPLAY_CLEAN;
        }
    }
    s->in_flight = false;
}

void display_scheduler_retry(display_scheduler_t *s)
{
    s->faulted = false;
    s->failures = 0;
    s->presented_valid = false;
    if (s->has_desired) { s->pending = true; s->desired_info.quality = DISPLAY_CLEAN; }
}

void display_scheduler_reject(display_scheduler_t *s)
{
    if (!s->in_flight) return;
    ++s->rejected;
    if (s->has_desired && s->desired_info.sequence == s->active_info.sequence)
        s->has_desired = false;
    s->in_flight = false;
}

bool display_map_point(unsigned orientation, int32_t x, int32_t y, int32_t *px, int32_t *py)
{
    switch (orientation) {
    case 1: *px = DISPLAY_PANEL_WIDTH - 1 - y; *py = x; break;
    case 2: *px = DISPLAY_PANEL_WIDTH - 1 - x; *py = DISPLAY_PANEL_HEIGHT - 1 - y; break;
    case 3: *px = y; *py = DISPLAY_PANEL_HEIGHT - 1 - x; break;
    default: *px = x; *py = y; break;
    }
    return *px >= 0 && *px < DISPLAY_PANEL_WIDTH && *py >= 0 && *py < DISPLAY_PANEL_HEIGHT;
}

bool display_map_area(unsigned orientation, const epd_refresh_rect_t *screen, epd_refresh_rect_t *panel)
{
    if (!screen || !panel || screen->x1 > screen->x2 || screen->y1 > screen->y2) return false;
    *panel = (epd_refresh_rect_t){DISPLAY_PANEL_WIDTH, DISPLAY_PANEL_HEIGHT, -1, -1};
    for (unsigned i = 0; i < 4; ++i) {
        int32_t px, py;
        if (!display_map_point(orientation, i & 1 ? screen->x2 : screen->x1,
                               i & 2 ? screen->y2 : screen->y1, &px, &py)) return false;
        if (px < panel->x1) panel->x1 = px;
        if (py < panel->y1) panel->y1 = py;
        if (px > panel->x2) panel->x2 = px;
        if (py > panel->y2) panel->y2 = py;
    }
    return true;
}

void display_frame_write_i1(uint8_t *frame, unsigned orientation,
                            const epd_refresh_rect_t *area, const uint8_t *pixels, size_t stride)
{
    for (int32_t y = area->y1; y <= area->y2; ++y) {
        for (int32_t x = area->x1; x <= area->x2; ++x) {
            int32_t px, py;
            if (!display_map_point(orientation, x, y, &px, &py)) continue;
            size_t source = (size_t)(y - area->y1) * stride + (x - area->x1) / 8;
            uint8_t value = pixels[source] & (1U << (7 - ((x - area->x1) & 7)));
            size_t destination = (size_t)px * DISPLAY_PANEL_STRIDE + py / 8;
            uint8_t mask = (uint8_t)(1U << (7 - (py & 7)));
            if (value) frame[destination] |= mask;
            else frame[destination] &= (uint8_t)~mask;
        }
    }
}

void display_frame_apply_window(uint8_t *destination, const uint8_t *source,
                                const epd_refresh_rect_t *window)
{
    for (int x = window->x1; x <= window->x2; ++x) {
        size_t offset = (size_t)x * DISPLAY_PANEL_STRIDE + window->y1 / 8;
        memcpy(destination + offset, source + offset, (window->y2 - window->y1 + 1) / 8);
    }
}
