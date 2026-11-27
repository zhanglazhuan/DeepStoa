#include "display_panel_profile.h"
#include "sdkconfig.h"

#ifndef CONFIG_DEEPSTOA_EPD_WINDOW_UPDATES
#define CONFIG_DEEPSTOA_EPD_WINDOW_UPDATES 0
#endif
#ifndef CONFIG_DEEPSTOA_EPD_REQUIRE_QUALIFIED_WINDOWS
#define CONFIG_DEEPSTOA_EPD_REQUIRE_QUALIFIED_WINDOWS 0
#endif

const display_panel_config_t *display_panel_deepstoa_profile(void)
{
    static const display_panel_config_t config = {
        .name = "DeepStoa V1.1", .panel_name = "GDEM0397T81P",
        .driver = &display_gdem0397t81p_driver,
        .enable_windows = CONFIG_DEEPSTOA_EPD_WINDOW_UPDATES,
        /* Host tests qualify code paths, not panel/OTP optical behavior. */
        .windows_qualified = false, .gray_qualified = false,
        .require_qualified_windows = CONFIG_DEEPSTOA_EPD_REQUIRE_QUALIFIED_WINDOWS,
    };
    return &config;
}
