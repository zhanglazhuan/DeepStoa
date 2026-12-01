idf_component_register(SRCS "power.c" "power_policy.c" INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES battery events controller uilv appmgr audio logs usb_storage aw9523 esp_timer esp_hw_support driver)
