idf_component_register(SRCS "usb_storage.c" "usb_disk.c" INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES controller aw9523 audio logs ota app_update esp_timer esp_hw_support esp_tinyusb)
