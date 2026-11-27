idf_component_register(
    SRCS "t_battery.c"
    INCLUDE_DIRS "." "../../../boards/esp32s3"
    REQUIRES esp_adc driver aw9523
)
