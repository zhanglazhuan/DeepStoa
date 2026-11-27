/* Generic transaction lifecycle. Backend descriptors own device operations;
 * board profiles own policy. This file has no vendor or ESP-IDF dependencies. */
#include "display_panel.h"
#include "display_panel_profile.h"
#include <string.h>

static bool valid_config(const display_panel_config_t *config)
{
    if (!config || !config->name || !config->panel_name || !config->driver) return false;
    const display_driver_ops_t *ops = &config->driver->ops;
    const display_capabilities_t *caps = &config->driver->capabilities;
    if (!ops->open || !ops->begin || !ops->wait_ready || !ops->initialize || !ops->start ||
        !ops->finish || !ops->seed_previous || !ops->sleep) return false;
    /* Current compositor layout is fixed. Reject incompatible backends rather
     * than claiming that different panel geometries work without a new mapper. */
    if (caps->width != DISPLAY_PANEL_WIDTH || caps->height != DISPLAY_PANEL_HEIGHT ||
        caps->stride_bytes != DISPLAY_PANEL_STRIDE || caps->plane_bytes != DISPLAY_PLANE_BYTES)
        return false;
    if (caps->mono_windows && (!caps->window_align_x || !caps->window_align_y ||
        caps->window_align_x % 8 || caps->window_align_y % 8 ||
        caps->width % caps->window_align_x || caps->height % caps->window_align_y)) return false;
    return !caps->absolute_gray || caps->gray_levels == 4;
}

void display_panel_open(display_panel_t *panel, uint8_t *working)
{
    (void)display_panel_open_with_config(panel, working, display_panel_deepstoa_profile());
}

bool display_panel_open_with_config(display_panel_t *panel, uint8_t *working,
                                     const display_panel_config_t *config)
{
    *panel = (display_panel_t){.state = DISPLAY_PANEL_UNKNOWN, .working = working, .phase = DISPLAY_PHASE_OPEN};
    if (!working || !valid_config(config)) {
        panel->error = DISPLAY_ERROR_INVALID_REQUEST;
        return false;
    }
    panel->config = *config;
    memset(working, 0xff, DISPLAY_PLANE_BYTES);
    panel->error = config->driver->ops.open(config->driver_context);
    panel->configured = panel->error == DISPLAY_ERROR_NONE;
    return panel->configured;
}

bool display_panel_windows_allowed(const display_panel_t *panel)
{
    return panel->configured && panel->config.driver->capabilities.mono_windows &&
           panel->config.enable_windows &&
           (!panel->config.require_qualified_windows || panel->config.windows_qualified);
}

bool display_panel_get_info(const display_panel_t *panel, display_panel_info_t *info)
{
    if (!panel->configured || !info) return false;
    *info = (display_panel_info_t) {
        .profile_name = panel->config.name, .panel_name = panel->config.panel_name,
        .capabilities = panel->config.driver->capabilities,
        .windows_enabled = display_panel_windows_allowed(panel),
        .windows_qualified = panel->config.windows_qualified,
        .gray_qualified = panel->config.gray_qualified,
    };
    return true;
}

bool display_error_retryable(display_error_t error)
{
    return error == DISPLAY_ERROR_BUSY_TIMEOUT || error == DISPLAY_ERROR_IO;
}

const char *display_error_name(display_error_t error)
{
    switch (error) {
    case DISPLAY_ERROR_NONE: return "OK";
    case DISPLAY_ERROR_BUSY_TIMEOUT: return "BUSY_TIMEOUT";
    case DISPLAY_ERROR_IO: return "IO";
    case DISPLAY_ERROR_UNSUPPORTED: return "UNSUPPORTED";
    case DISPLAY_ERROR_INVALID_REQUEST: return "INVALID_REQUEST";
    case DISPLAY_ERROR_BUSY: return "TRANSACTION_BUSY";
    default: return "UNKNOWN";
    }
}

static display_start_t failed(display_panel_t *panel, display_error_t error)
{
    /* Only prepare_plan rejects without side effects. Once backend execution
     * starts, even an unexpected UNSUPPORTED result leaves hardware uncertain. */
    panel->error = display_error_retryable(error) ? error : DISPLAY_ERROR_IO;
    panel->state = DISPLAY_PANEL_FAULT;
    panel->active = panel->deferred = panel->committed = false;
    return DISPLAY_START_ERROR;
}

static display_error_t seed_previous(display_panel_t *panel)
{
    panel->phase = DISPLAY_PHASE_BASELINE;
    return panel->config.driver->ops.seed_previous(panel->config.driver_context, panel->working);
}

/* An idle BUSY pin only ends a waveform. Advance the physical working image
 * and seed its baseline BEFORE allowing the next window or declaring commit. */
static display_error_t complete_step(display_panel_t *panel)
{
    display_plan_kind_t kind = panel->transaction.kind;
    if (kind == DISPLAY_PLAN_GRAY) panel->state = DISPLAY_PANEL_GRAY;
    else {
        if (kind == DISPLAY_PLAN_WINDOWS)
            display_frame_apply_window(panel->working, panel->plane0, &panel->transaction.windows[panel->step]);
        else memcpy(panel->working, panel->plane0, DISPLAY_PLANE_BYTES);
        panel->state = kind == DISPLAY_PLAN_FAST ? DISPLAY_PANEL_FAST_MONO : DISPLAY_PANEL_MONO;
        display_error_t error = seed_previous(panel);
        if (error != DISPLAY_ERROR_NONE) return error;
    }
    ++panel->step;
    return DISPLAY_ERROR_NONE;
}

/* Run inline-completing steps, stopping at a genuinely deferred waveform. */
static display_start_t advance(display_panel_t *panel)
{
    unsigned steps = panel->transaction.kind == DISPLAY_PLAN_WINDOWS ? panel->transaction.count : 1;
    while (panel->step < steps) {
        const epd_refresh_rect_t *window = panel->transaction.kind == DISPLAY_PLAN_WINDOWS
            ? &panel->transaction.windows[panel->step] : NULL;
        panel->phase = DISPLAY_PHASE_START;
        display_start_result_t result = panel->config.driver->ops.start(panel->config.driver_context,
            panel->transaction.kind, window, panel->plane0, panel->plane1);
        ++panel->activations;
        if (result.state == DISPLAY_START_ERROR || result.error != DISPLAY_ERROR_NONE)
            return failed(panel, result.error == DISPLAY_ERROR_NONE ? DISPLAY_ERROR_IO : result.error);
        if (result.state == DISPLAY_START_PENDING) {
            if (!(panel->config.driver->capabilities.deferred_modes & (1u << panel->transaction.kind))) {
                /* Drain a misdeclared backend before recovery. Hardware may
                 * already have changed, so treat this as I/O uncertainty. */
                panel->phase = DISPLAY_PHASE_FINISH;
                (void)panel->config.driver->ops.finish(panel->config.driver_context);
                return failed(panel, DISPLAY_ERROR_IO);
            }
            panel->deferred = true;
            return DISPLAY_START_PENDING;
        }
        if (result.state != DISPLAY_START_COMPLETE) return failed(panel, DISPLAY_ERROR_IO);
        display_error_t error = complete_step(panel);
        if (error != DISPLAY_ERROR_NONE) return failed(panel, error);
    }
    panel->active = panel->deferred = false;
    /* This is part of the transaction, not a racing external power request.
     * Wake is handled by prepare_plan: sleeping RAM is never a diff baseline. */
    if (panel->transaction.sleep_after && !display_panel_sleep(panel)) return DISPLAY_START_ERROR;
    panel->committed = true;
    panel->error = DISPLAY_ERROR_NONE;
    panel->phase = DISPLAY_PHASE_IDLE;
    return DISPLAY_START_COMPLETE;
}

static display_error_t prepare_plan(display_panel_t *panel, const display_plan_t *plan,
                                    const uint8_t *plane0, const uint8_t *plane1)
{
    if (!plan || plan->kind < DISPLAY_PLAN_NONE || plan->kind > DISPLAY_PLAN_GRAY)
        return DISPLAY_ERROR_INVALID_REQUEST;
    if (plan->kind != DISPLAY_PLAN_NONE && !plane0) return DISPLAY_ERROR_INVALID_REQUEST;
    const display_capabilities_t *caps = &panel->config.driver->capabilities;
    if (plan->kind == DISPLAY_PLAN_GRAY && !plane1) return DISPLAY_ERROR_INVALID_REQUEST;
    if (plan->kind == DISPLAY_PLAN_GRAY && !caps->absolute_gray) return DISPLAY_ERROR_UNSUPPORTED;
    panel->transaction = *plan;
    if (plan->kind == DISPLAY_PLAN_WINDOWS) {
        if (!plan->count || plan->count > DISPLAY_MAX_WINDOWS) return DISPLAY_ERROR_INVALID_REQUEST;
        bool aligned = true;
        for (unsigned i = 0; i < plan->count; ++i) {
            const epd_refresh_rect_t *w = &plan->windows[i];
            if (w->x1 < 0 || w->y1 < 0 || w->x1 > w->x2 || w->y1 > w->y2 ||
                w->x2 >= caps->width || w->y2 >= caps->height) return DISPLAY_ERROR_INVALID_REQUEST;
            if (caps->mono_windows &&
                (w->x1 % caps->window_align_x || (w->x2 + 1) % caps->window_align_x ||
                 w->y1 % caps->window_align_y || (w->y2 + 1) % caps->window_align_y)) aligned = false;
        }
        if (!display_panel_windows_allowed(panel) || !aligned) panel->transaction.kind = DISPLAY_PLAN_WHOLE;
    }
    if (panel->transaction.kind == DISPLAY_PLAN_FAST && !caps->fast_full)
        panel->transaction.kind = DISPLAY_PLAN_CLEAN;
    /* The complete target already includes the requested window. Cold/wake or
     * gray-to-mono requires an absolute clean; never diff against unknown RAM. */
    if (panel->transaction.kind != DISPLAY_PLAN_GRAY && panel->transaction.kind != DISPLAY_PLAN_NONE &&
        panel->state != DISPLAY_PANEL_MONO && panel->state != DISPLAY_PANEL_FAST_MONO)
        panel->transaction.kind = DISPLAY_PLAN_CLEAN;
    if (panel->transaction.kind != DISPLAY_PLAN_WINDOWS) panel->transaction.count = 0;
    return DISPLAY_ERROR_NONE;
}

display_start_t display_panel_start(display_panel_t *panel, const display_plan_t *plan,
                                    const uint8_t *plane0, const uint8_t *plane1)
{
    /* Misuse must not destroy an existing transaction or its immutable pointers. */
    if (panel->active) { panel->error = DISPLAY_ERROR_BUSY; return DISPLAY_START_ERROR; }
    if (!panel->configured) { panel->error = DISPLAY_ERROR_INVALID_REQUEST; return DISPLAY_START_ERROR; }
    panel->phase = DISPLAY_PHASE_PREFLIGHT;
    panel->error = prepare_plan(panel, plan, plane0, plane1);
    if (panel->error != DISPLAY_ERROR_NONE) return DISPLAY_START_ERROR; /* No bus writes. */
    if (plan->kind == DISPLAY_PLAN_NONE) {
        if (plan->sleep_after) {
            if (!display_panel_sleep(panel)) return DISPLAY_START_ERROR;
            panel->committed = true;
        }
        return DISPLAY_START_COMPLETE;
    }
    panel->active = true;
    panel->committed = panel->deferred = false;
    panel->plane0 = plane0; panel->plane1 = plane1; panel->step = 0;
    const display_driver_ops_t *ops = &panel->config.driver->ops;
    void *context = panel->config.driver_context;
    ops->begin(context);
    panel->phase = DISPLAY_PHASE_PREFLIGHT;
    bool resettable = panel->state == DISPLAY_PANEL_UNKNOWN || panel->state == DISPLAY_PANEL_FAULT ||
                      panel->state == DISPLAY_PANEL_SLEEPING;
    display_error_t error = resettable ? DISPLAY_ERROR_NONE : ops->wait_ready(context);
    if (error != DISPLAY_ERROR_NONE) return failed(panel, error);
    display_plan_kind_t kind = panel->transaction.kind;
    bool initialize = kind == DISPLAY_PLAN_CLEAN || kind == DISPLAY_PLAN_FAST ||
                      (kind == DISPLAY_PLAN_GRAY && panel->state != DISPLAY_PANEL_GRAY);
    bool leave_fast = panel->state == DISPLAY_PANEL_FAST_MONO &&
                      (kind == DISPLAY_PLAN_WHOLE || kind == DISPLAY_PLAN_WINDOWS);
    if (initialize || leave_fast) {
        panel->phase = DISPLAY_PHASE_INITIALIZE;
        error = ops->initialize(context, kind == DISPLAY_PLAN_GRAY ? DISPLAY_INIT_GRAY :
                                 kind == DISPLAY_PLAN_FAST ? DISPLAY_INIT_FAST : DISPLAY_INIT_MONO);
        if (error != DISPLAY_ERROR_NONE) return failed(panel, error);
        if (leave_fast) {
            error = seed_previous(panel);
            if (error != DISPLAY_ERROR_NONE) return failed(panel, error);
            panel->state = DISPLAY_PANEL_MONO;
        }
    }
    return advance(panel);
}

bool display_panel_finish(display_panel_t *panel)
{
    if (!panel->active) return panel->committed;
    const display_driver_ops_t *ops = &panel->config.driver->ops;
    while (panel->active) {
        if (panel->deferred) {
            panel->phase = DISPLAY_PHASE_FINISH;
            display_error_t error = ops->finish(panel->config.driver_context);
            if (error != DISPLAY_ERROR_NONE) { failed(panel, error); return false; }
            panel->deferred = false;
            error = complete_step(panel);
            if (error != DISPLAY_ERROR_NONE) { failed(panel, error); return false; }
        }
        if (advance(panel) == DISPLAY_START_ERROR) return false;
    }
    return panel->committed;
}

bool display_panel_present(display_panel_t *panel, const display_plan_t *plan,
                            const uint8_t *plane0, const uint8_t *plane1)
{
    display_start_t result = display_panel_start(panel, plan, plane0, plane1);
    return result == DISPLAY_START_COMPLETE ||
           (result == DISPLAY_START_PENDING && display_panel_finish(panel));
}
bool display_panel_committed(const display_panel_t *panel) { return panel->committed && !panel->active; }

bool display_panel_sleep(display_panel_t *panel)
{
    if (panel->active) { panel->error = DISPLAY_ERROR_BUSY; return false; }
    if (!panel->configured) { panel->error = DISPLAY_ERROR_INVALID_REQUEST; return false; }
    if (panel->state == DISPLAY_PANEL_SLEEPING) return true;
    if (panel->state != DISPLAY_PANEL_UNKNOWN) {
        const display_driver_ops_t *ops = &panel->config.driver->ops;
        ops->begin(panel->config.driver_context);
        panel->phase = DISPLAY_PHASE_SLEEP;
        display_error_t error = ops->wait_ready(panel->config.driver_context);
        if (error == DISPLAY_ERROR_NONE) error = ops->sleep(panel->config.driver_context);
        if (error != DISPLAY_ERROR_NONE) { failed(panel, error); return false; }
    }
    panel->state = DISPLAY_PANEL_SLEEPING;
    panel->committed = false;
    panel->phase = DISPLAY_PHASE_IDLE;
    panel->error = DISPLAY_ERROR_NONE;
    return true;
}

bool display_panel_forget(display_panel_t *panel)
{
    if (panel->active) { panel->error = DISPLAY_ERROR_BUSY; return false; }
    panel->state = DISPLAY_PANEL_UNKNOWN;
    panel->committed = false;
    return true;
}
