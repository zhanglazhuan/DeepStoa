set(ANKI_SAMPLE_DATA "${CMAKE_CURRENT_LIST_DIR}/../anki_samples.json")
option(T_SD_WRITE_WALLPAPER "Provision wallpaper PNG samples instead of Anki" OFF)
set(T_SD_WALLPAPER_DIR "" CACHE PATH "Folder containing prepared 480x800 wallpaper01..03.png")
set(SD_TEST_SOURCES "t_sd.c")
if(CONFIG_T_SD_USB_MSC)
    list(APPEND SD_TEST_SOURCES "usb_sd.c")
endif()
if(T_SD_WRITE_WALLPAPER)
    list(APPEND SD_TEST_SOURCES "wallpaper_samples.c")
endif()
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
set(ANKI_SAMPLE_HEADER "${CMAKE_CURRENT_BINARY_DIR}/anki_samples.h")
add_custom_command(
    OUTPUT "${ANKI_SAMPLE_HEADER}"
    COMMAND ${PYTHON} "${CMAKE_CURRENT_LIST_DIR}/../generate_anki_samples.py"
            "${ANKI_SAMPLE_DATA}" "${ANKI_SAMPLE_HEADER}"
    DEPENDS "${ANKI_SAMPLE_DATA}" "${CMAKE_CURRENT_LIST_DIR}/../generate_anki_samples.py"
            "${CMAKE_CURRENT_LIST_DIR}/../legacy_anki_samples.json"
    VERBATIM
)
endif()
idf_component_register(
    SRCS ${SD_TEST_SOURCES}
    INCLUDE_DIRS "." "../../../boards/esp32s3" "${CMAKE_CURRENT_BINARY_DIR}"
    REQUIRES driver fatfs sdmmc aw9523 esp_tinyusb esp_timer esp_hw_support
)
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_sources(${COMPONENT_LIB} PRIVATE "${ANKI_SAMPLE_HEADER}")
    if(T_SD_WRITE_WALLPAPER)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE T_SD_WRITE_WALLPAPER=1)
        foreach(INDEX 01 02 03)
            set(IMAGE_FILE "${T_SD_WALLPAPER_DIR}/wallpaper${INDEX}.png")
            if(NOT EXISTS "${IMAGE_FILE}")
                message(FATAL_ERROR "Missing ${IMAGE_FILE}; prepare 480x800 SD samples first")
            endif()
            target_add_binary_data(${COMPONENT_LIB} "${IMAGE_FILE}" BINARY
                                   RENAME_TO "sd_wallpaper${INDEX}_png")
        endforeach()
    endif()
endif()
