# SPDX-License-Identifier: GPL-3.0-or-later
#
# LampSmartBridge32 firmware. The build directory and sdkconfig go outside
# the source tree (README.md#building).

cmake_minimum_required(VERSION 3.16)

# esp-homekit-sdk (README.md#building): HOMEKIT_PATH, else ~/esp/esp-homekit-sdk.
if(DEFINED ENV{HOMEKIT_PATH})
    set(LSB_HOMEKIT_PATH "$ENV{HOMEKIT_PATH}")
else()
    set(LSB_HOMEKIT_PATH "$ENV{HOME}/esp/esp-homekit-sdk")
endif()
if(NOT EXISTS "${LSB_HOMEKIT_PATH}/components/homekit/esp_hap_core")
    message(FATAL_ERROR "esp-homekit-sdk not found at ${LSB_HOMEKIT_PATH}: clone it there or set HOMEKIT_PATH")
endif()
set(EXTRA_COMPONENT_DIRS "${LSB_HOMEKIT_PATH}/components/homekit")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only the components main/ pulls in are built.
idf_build_set_property(MINIMAL_BUILD ON)

project(lampsmartbridge32)
