set(ANKI_SAMPLE_DATA "${CMAKE_CURRENT_LIST_DIR}/../anki_samples.json")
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
    SRCS "t_sd.c"
    INCLUDE_DIRS "." "../../../boards/esp32s3" "${CMAKE_CURRENT_BINARY_DIR}"
    REQUIRES driver fatfs sdmmc aw9523
)
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_sources(${COMPONENT_LIB} PRIVATE "${ANKI_SAMPLE_HEADER}")
endif()
