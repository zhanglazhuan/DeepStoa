idf_component_register(
    SRCS "app_manager.c"
    INCLUDE_DIRS "."
    REQUIRES lvgl freertos esp_system
    PRIV_REQUIRES controller
)
