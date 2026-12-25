cmake_minimum_required(VERSION 3.16)

set(IDF_TARGET "esp32s3")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(smartwatch_60hz)

if(CONFIG_BT_ACL_CONNECTIONS LESS 3 OR CONFIG_BT_CTRL_BLE_MAX_ACT LESS 5)
    message(FATAL_ERROR
        "Stale/insufficient sdkconfig: require CONFIG_BT_ACL_CONNECTIONS=3 "
        "and CONFIG_BT_CTRL_BLE_MAX_ACT=5 (2 S01 fobs + TTC GATT server/phone). "
        "Delete stale sdkconfig and rebuild from sdkconfig.defaults: "
        "rm -f sdkconfig && idf.py build")
endif()
