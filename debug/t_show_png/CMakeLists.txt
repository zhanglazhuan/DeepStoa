cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET esp32s3)

set(DEEPSTOA_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(EXTRA_COMPONENT_DIRS
    "${DEEPSTOA_ROOT}/drivers/aw9523"
    "${DEEPSTOA_ROOT}/components/image_loader"
)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(t_show_png)
