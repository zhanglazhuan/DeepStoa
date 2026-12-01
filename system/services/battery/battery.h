#ifndef SYS_BATTERY_H
#define SYS_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* V1.1 GPIO7 ADC x2; AW9523 P1.0 USB / P1.1 CHAG, both active low.
 * Sample voltage every 5min, charging every 5s, plus an initial sample.
 * Fire APP_EVENT_BATTERY_CHANGED on percentage/charging/USB/validity changes.
 * Call on the LVGL thread after display/shared I2C and status bar init.
 * Does not reset AW9523 or reconfigure its bus or power rails. */
void battery_init(void);

/** Optional board-provided battery gauge backend. Both callbacks are required. */
typedef struct {
    bool (*read_voltage_mv)(int *out_mv, void *user_data);
    bool (*read_charging)(bool *out_charging, void *user_data);
    void *user_data;
} battery_backend_t;

/** Register before battery_init(); no I2C or GPIO is created here. */
void battery_set_backend(const battery_backend_t *backend);

/* Last quantized percent 0..100 (-1 before the first sample). */
int  battery_get_percent(void);

/* USB present and CHAG low; false when unknown. */
bool battery_is_charging(void);
bool battery_charging_is_known(void);

/* Cable presence is independent of CHAG (which releases when fully charged).
 * Unknown with the optional legacy gauge backend. UI thread only. */
bool battery_usb_is_known(void);
bool battery_usb_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif /* SYS_BATTERY_H */
