# DeepStoa — ESP-IDF v5.5.3 project
cmake_minimum_required(VERSION 3.16)

# Keep factory images and OTA releases on the same checked-in version.
file(STRINGS "${CMAKE_SOURCE_DIR}/version.txt" DEEPSTOA_VERSION)
if(NOT DEEPSTOA_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "version.txt must contain a numeric x.y.z version")
endif()
if(DEFINED PROJECT_VER AND NOT PROJECT_VER STREQUAL DEEPSTOA_VERSION)
    message(FATAL_ERROR "PROJECT_VER differs from version.txt; remove the override with idf.py -U PROJECT_VER reconfigure")
endif()
set(PROJECT_VER "${DEEPSTOA_VERSION}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/version.txt")

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_SOURCE_DIR}/drivers/aw9523
    ${CMAKE_SOURCE_DIR}/drivers/board_audio
    ${CMAKE_SOURCE_DIR}/drivers/qmi8658
    ${CMAKE_SOURCE_DIR}/drivers/shtc3
    ${CMAKE_SOURCE_DIR}/drivers/es8311
    ${CMAKE_SOURCE_DIR}/drivers/axp2101
    ${CMAKE_SOURCE_DIR}/drivers/pcf85063
    ${CMAKE_SOURCE_DIR}/drivers/ft6336
    ${CMAKE_SOURCE_DIR}/system/controller
    ${CMAKE_SOURCE_DIR}/system/appmgr
    ${CMAKE_SOURCE_DIR}/system/uilv
    ${CMAKE_SOURCE_DIR}/system/launcher
    ${CMAKE_SOURCE_DIR}/system/events
    ${CMAKE_SOURCE_DIR}/system/services/logs
    ${CMAKE_SOURCE_DIR}/system/services/monitor
    ${CMAKE_SOURCE_DIR}/system/services/battery
    ${CMAKE_SOURCE_DIR}/system/services/power
    ${CMAKE_SOURCE_DIR}/system/services/wifi
    ${CMAKE_SOURCE_DIR}/system/services/time
    ${CMAKE_SOURCE_DIR}/system/services/weather_service
    ${CMAKE_SOURCE_DIR}/system/services/alarm
    ${CMAKE_SOURCE_DIR}/system/services/flash
    ${CMAKE_SOURCE_DIR}/system/services/audio
    ${CMAKE_SOURCE_DIR}/system/services/ota
    ${CMAKE_SOURCE_DIR}/system/services/usb_storage
    ${CMAKE_SOURCE_DIR}/system/services/lockscreen
    ${CMAKE_SOURCE_DIR}/system/services/pomodoro_service
    ${CMAKE_SOURCE_DIR}/apps/settings
    ${CMAKE_SOURCE_DIR}/apps/wallpaper
    ${CMAKE_SOURCE_DIR}/apps/clock
    ${CMAKE_SOURCE_DIR}/apps/player
    ${CMAKE_SOURCE_DIR}/apps/anki
    ${CMAKE_SOURCE_DIR}/apps/calendar
    ${CMAKE_SOURCE_DIR}/apps/chat
    ${CMAKE_SOURCE_DIR}/apps/news
    ${CMAKE_SOURCE_DIR}/apps/reader
    ${CMAKE_SOURCE_DIR}/apps/todolist
    ${CMAKE_SOURCE_DIR}/apps/tovo
    ${CMAKE_SOURCE_DIR}/apps/pomodoro
    ${CMAKE_SOURCE_DIR}/apps/mistakebook
    ${CMAKE_SOURCE_DIR}/apps/weather
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(DeepStoa)
if(CONFIG_APP_PROJECT_VER_FROM_CONFIG)
    message(FATAL_ERROR "Disable CONFIG_APP_PROJECT_VER_FROM_CONFIG; use version.txt")
endif()
# Keep the codec's paired TX disabled if slot/DMA reconfiguration fails.
# Apply after project() so Component Manager has materialized the dependency.
idf_component_get_property(codec_dir espressif__esp_codec_dev COMPONENT_DIR)
set(codec_i2s_source "${codec_dir}/platform/audio_codec_data_i2s.c")
file(READ "${codec_i2s_source}" codec_i2s_content)
set(codec_i2s_before [=[        ret = set_drv_fs(channel, true, bits_per_sample, i2s_data->clk_src, fs);
        _i2s_drv_enable(paired, true, true);]=])
set(codec_i2s_after [=[        ret = set_drv_fs(channel, true, bits_per_sample, i2s_data->clk_src, fs);
        if (ret != ESP_CODEC_DEV_OK) {
            return ret;
        }
        ret = _i2s_drv_enable(paired, true, true);]=])
string(FIND "${codec_i2s_content}" "${codec_i2s_after}" codec_guard_found)
if(codec_guard_found EQUAL -1)
    string(FIND "${codec_i2s_content}" "${codec_i2s_before}" codec_original_found)
    if(codec_original_found EQUAL -1)
        message(FATAL_ERROR "Codec I2S source changed: review paired TX reconfiguration error handling")
    endif()
    string(REPLACE "${codec_i2s_before}" "${codec_i2s_after}" codec_i2s_content "${codec_i2s_content}")
    file(WRITE "${codec_i2s_source}" "${codec_i2s_content}")
endif()

# esp_codec_dev_open must propagate data-interface errors before enabling DMA.
set(codec_open_source "${codec_dir}/esp_codec_dev.c")
file(READ "${codec_open_source}" codec_open_content)
set(codec_open_before [=[    if (data_if->set_fmt) {
        data_if->set_fmt(data_if, dev->dev_caps, fs);
    }
    if (data_if->enable) {
        data_if->enable(data_if, dev->dev_caps, true);
    }]=])
set(codec_open_after [=[    if (data_if->set_fmt) {
        int ret = data_if->set_fmt(data_if, dev->dev_caps, fs);
        if (ret != ESP_CODEC_DEV_OK) {
            dev->input_opened = false;
            dev->output_opened = false;
            return ret;
        }
    }
    if (data_if->enable) {
        int ret = data_if->enable(data_if, dev->dev_caps, true);
        if (ret != ESP_CODEC_DEV_OK) {
            data_if->enable(data_if, dev->dev_caps, false);
            dev->input_opened = false;
            dev->output_opened = false;
            return ret;
        }
    }]=])
string(FIND "${codec_open_content}" "${codec_open_after}" codec_open_guard_found)
if(codec_open_guard_found EQUAL -1)
    string(FIND "${codec_open_content}" "${codec_open_before}" codec_open_original_found)
    if(codec_open_original_found EQUAL -1)
        message(FATAL_ERROR "Codec open source changed: review data interface error handling")
    endif()
    string(REPLACE "${codec_open_before}" "${codec_open_after}" codec_open_content "${codec_open_content}")
    file(WRITE "${codec_open_source}" "${codec_open_content}")
endif()

# Workaround GCC ICE (Segfault during IRA pass) in esp_lcd_panel_rgb.c
# triggered by SPIRAM=y inflating code paths. We don't use RGB LCD at all,
# so lower optimization for this file to avoid the compiler crash.
set_source_files_properties(
    "${IDF_PATH}/components/esp_lcd/rgb/esp_lcd_panel_rgb.c"
    PROPERTIES COMPILE_OPTIONS "-O0")
