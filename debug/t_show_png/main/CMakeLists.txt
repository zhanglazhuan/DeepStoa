set(DISPLAY_TEST_DIR "${CMAKE_CURRENT_LIST_DIR}/../../t_display/main")
idf_component_register(
    SRCS "t_show_png.c" "png_to_epd.c" "${DISPLAY_TEST_DIR}/epd_display.c"
    INCLUDE_DIRS "." "${DISPLAY_TEST_DIR}" "../../../boards/esp32s3"
    REQUIRES driver aw9523 image_loader fatfs sdmmc
    PRIV_REQUIRES esp_timer esp_psram
)
