/* Native adapter only. The original GDEM implementation is not modified. */
#include "display_panel_driver.h"
#include "Display_EPD_W21.h"
#include "esp_err.h"

static bool s_bus_open;

static display_error_t io_error(void)
{
    int error = epd_transaction_error();
    return error == ESP_OK ? DISPLAY_ERROR_NONE :
           error == ESP_ERR_TIMEOUT ? DISPLAY_ERROR_BUSY_TIMEOUT : DISPLAY_ERROR_IO;
}

static display_error_t open_bus(void *context)
{
    (void)context;
    if (!s_bus_open) { epd_gpio_config(); s_bus_open = true; }
    return DISPLAY_ERROR_NONE;
}
static void begin(void *context) { (void)context; epd_transaction_begin(); }
static display_error_t wait_ready(void *context)
{
    (void)context;
    display_error_t error = io_error();
    if (error != DISPLAY_ERROR_NONE) return error;
    if (!epd_wait_ready()) return DISPLAY_ERROR_BUSY_TIMEOUT;
    return io_error();
}
static display_error_t initialize(void *context, display_init_t mode)
{
    switch (mode) {
    case DISPLAY_INIT_MONO: EPD_HW_Init(); break;
    case DISPLAY_INIT_FAST: EPD_HW_Init_Fast(); break;
    case DISPLAY_INIT_GRAY: EPD_HW_Init_4G(); break;
    default: return DISPLAY_ERROR_UNSUPPORTED;
    }
    return wait_ready(context);
}

static display_start_result_t start(void *context, display_plan_kind_t mode,
                                    const epd_refresh_rect_t *window,
                                    const uint8_t *plane0, const uint8_t *plane1)
{
    bool deferred = false;
    switch (mode) {
    case DISPLAY_PLAN_CLEAN: EPD_WhiteScreen_ALL(plane0); break;
    case DISPLAY_PLAN_FAST: EPD_WhiteScreen_ALL_Fast(plane0); break;
    case DISPLAY_PLAN_GRAY: EPD_Update_4Gray_WithBuffers(plane0, plane1); break;
    case DISPLAY_PLAN_WHOLE: EPD_Dis_PartAll_Async(plane0); deferred = true; break;
    case DISPLAY_PLAN_WINDOWS:
        EPD_Dis_Part_Window_Activate();
        EPD_Dis_Part_Window_Async(window->y1, window->x1, window->y2, window->x2,
                                   plane0, DISPLAY_PANEL_STRIDE);
        deferred = true;
        break;
    default: return (display_start_result_t){DISPLAY_START_ERROR, DISPLAY_ERROR_UNSUPPORTED};
    }
    display_error_t error = deferred ? io_error() : wait_ready(context);
    return (display_start_result_t) {
        error != DISPLAY_ERROR_NONE ? DISPLAY_START_ERROR :
        deferred ? DISPLAY_START_PENDING : DISPLAY_START_COMPLETE, error
    };
}

static display_error_t seed_previous(void *context, const uint8_t *frame)
{
    (void)context;
    EPD_Sync_Base_Map(frame);
    return io_error();
}
static display_error_t sleep_panel(void *context)
{
    (void)context;
    EPD_DeepSleep();
    return io_error();
}

const display_panel_driver_t display_gdem0397t81p_driver = {
    .capabilities = {
        .driver_name = "gdem0397t81p-native", .controller_name = "SSD1677",
        .width = DISPLAY_PANEL_WIDTH, .height = DISPLAY_PANEL_HEIGHT,
        .stride_bytes = DISPLAY_PANEL_STRIDE, .plane_bytes = DISPLAY_PLANE_BYTES,
        .window_align_x = 8, .window_align_y = 8,
        .gray_levels = 4, .mono_windows = true, .fast_full = true,
        .absolute_gray = true, .gray_overlay = false,
        .deferred_modes = (1u << DISPLAY_PLAN_WHOLE) | (1u << DISPLAY_PLAN_WINDOWS),
    },
    .ops = {
        .open = open_bus, .begin = begin, .wait_ready = wait_ready,
        .initialize = initialize, .start = start, .finish = wait_ready,
        .seed_previous = seed_previous, .sleep = sleep_panel,
    },
};
