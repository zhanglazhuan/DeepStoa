#ifndef DISPLAY_PANEL_PROFILE_H
#define DISPLAY_PANEL_PROFILE_H
#include "display_panel_driver.h"

/* Read-only board policy. No borrowed register sequences from other panels. */
const display_panel_config_t *display_panel_deepstoa_profile(void);

#endif
