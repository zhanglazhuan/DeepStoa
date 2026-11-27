#pragma once

/* Optional diagnostic: once per boot, after the station receives an IP.
 * Runs DNS/ICMP off the Wi-Fi event loop and never calls LVGL. */
void wifi_diagnostics_start(void);
