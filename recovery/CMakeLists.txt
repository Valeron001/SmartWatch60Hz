cmake_minimum_required(VERSION 3.16)

set(IDF_TARGET "esp32s3")
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../components/uni_display_raw" "${CMAKE_CURRENT_LIST_DIR}/../components/uni_diag_journal")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(smartwatch_recovery)
