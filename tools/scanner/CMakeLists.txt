# SPDX-License-Identifier: GPL-3.0-or-later
#
# BLE capture firmware: logs raw advertisements for tools/decode_capture.py.
# Build and flash it as described in tools/README.md.

cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(lsb_scanner)
