"""Exercise production UI ownership with real host LVGL and RTOS boundary mocks."""
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
work = ROOT / "build/ui_lifecycle_host"
work.mkdir(parents=True, exist_ok=True)
(work / "esp_log.h").write_text('#pragma once\n#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGE(...) ((void)0)\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGD(...) ((void)0)\n', encoding="utf-8")
(work / "esp_err.h").write_text('#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_NO_MEM 1\n#define ESP_ERR_INVALID_STATE 2\n#define ESP_ERR_INVALID_ARG 3\n', encoding="utf-8")
(work / "log_system.h").write_text('#pragma once\nstatic inline void log_page_nav(const char *a,const char *b) {(void)a;(void)b;}\n', encoding="utf-8")
(work / "display_control.h").write_text('#pragma once\nstatic inline void epd_display_scene_changed(void) {}\n', encoding="utf-8")
(work / "sd_access_guard.h").write_text('#pragma once\n#include <stdbool.h>\nstatic inline bool sd_access_guard_is_blocked(void) {return false;}\n', encoding="utf-8")
(work / "voice_recording.h").write_bytes((ROOT / "system/controller/voice_recording.h").read_bytes())
(work / "freertos").mkdir(exist_ok=True)
(work / "freertos/FreeRTOS.h").write_text('#pragma once\n#include <stdlib.h>\ntypedef void *SemaphoreHandle_t;\n#define portMAX_DELAY 0xffffffffU\n', encoding="utf-8")
(work / "freertos/task.h").write_text('#pragma once\n', encoding="utf-8")
(work / "freertos/semphr.h").write_text('#pragma once\n#include "FreeRTOS.h"\nstatic inline void *xSemaphoreCreateMutex(void) {return malloc(1);}\nstatic inline int xSemaphoreTake(void *m,unsigned t) {(void)m;(void)t;return 1;}\nstatic inline int xSemaphoreGive(void *m) {(void)m;return 1;}\nstatic inline void vSemaphoreDelete(void *m) {free(m);}\n', encoding="utf-8")
config = """#pragma once
#define LV_CONF_H
#define LV_COLOR_DEPTH 32
#define LV_USE_OS LV_OS_NONE
#define LV_MEM_SIZE (4U * 1024U * 1024U)
#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_USE_THORVG_INTERNAL 0
#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS 0
"""
config_path = work / "lv_conf.h"
if not config_path.exists() or config_path.read_text(encoding="utf-8") != config:
    config_path.write_text(config, encoding="utf-8")
cmake = f'''cmake_minimum_required(VERSION 3.16)
project(ui_lifecycle C CXX ASM)
set(LV_BUILD_CONF_PATH "{work.as_posix()}/lv_conf.h" CACHE STRING "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
add_subdirectory("{ROOT.as_posix()}/managed_components/lvgl__lvgl" lvgl)
add_executable(ui_lifecycle
 "{ROOT.as_posix()}/tools/tests/ui_lifecycle.c"
 "{ROOT.as_posix()}/tools/tests/audio_capture_lifecycle.c"
 "{ROOT.as_posix()}/tools/tests/mock_service_lifecycle.c"
 "{ROOT.as_posix()}/apps/chat/service/chat_svc_mock.c"
 "{ROOT.as_posix()}/apps/news/service/news_svc_mock.c"
 "{ROOT.as_posix()}/system/services/audio/audio_capture.c"
 "{ROOT.as_posix()}/apps/chat/service/chat_audio_i2s.c"
 "{ROOT.as_posix()}/system/uilv/widgets/lv_page.c"
 "{ROOT.as_posix()}/system/uilv/widgets/lv_tab.c"
 "{ROOT.as_posix()}/system/uilv/framework/page_navigator.c"
 "{ROOT.as_posix()}/system/appmgr/app_manager.c")
target_include_directories(ui_lifecycle PRIVATE "{work.as_posix()}"
 "{ROOT.as_posix()}/system/uilv/widgets" "{ROOT.as_posix()}/system/uilv/theme"
 "{ROOT.as_posix()}/system/services/audio"
 "{ROOT.as_posix()}/apps/chat/service" "{ROOT.as_posix()}/apps/news/service"
 "{ROOT.as_posix()}/system/uilv/framework" "{ROOT.as_posix()}/system/appmgr")
set_source_files_properties(
 "{ROOT.as_posix()}/apps/chat/service/chat_svc_mock.c"
 "{ROOT.as_posix()}/apps/news/service/news_svc_mock.c"
 PROPERTIES COMPILE_DEFINITIONS "lv_timer_create=test_timer_create")
target_link_libraries(ui_lifecycle PRIVATE lvgl m)
target_compile_options(ui_lifecycle PRIVATE -Wall -Wextra -Wno-unused-variable)
'''
(work / "CMakeLists.txt").write_text(cmake, encoding="utf-8")
make = shutil.which("mingw32-make")
if not make:
    raise RuntimeError("MinGW make is required for the host LVGL test")
build = work / "out"
subprocess.run(["cmake", "-S", str(work), "-B", str(build), "-G", "MinGW Makefiles",
                "-DCMAKE_C_COMPILER=" + (shutil.which("gcc") or "gcc"),
                "-DCMAKE_CXX_COMPILER=" + (shutil.which("g++") or "g++"),
                "-DCMAKE_BUILD_TYPE=Debug"], check=True, stdout=subprocess.DEVNULL)
subprocess.run(["cmake", "--build", str(build), "--parallel", "8"], check=True, stdout=subprocess.DEVNULL)
subprocess.run([str(build / "ui_lifecycle.exe")], check=True, timeout=30)
