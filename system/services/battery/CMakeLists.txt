idf_component_register(
    SRCS "battery.c"
    INCLUDE_DIRS "."
    REQUIRES lvgl events
    PRIV_REQUIRES esp_adc esp_timer aw9523
)
