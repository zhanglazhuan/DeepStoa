idf_component_register(SRCS "lockscreen.c" INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES lvgl controller image_loader uilv time esp_timer esp_hw_support)
