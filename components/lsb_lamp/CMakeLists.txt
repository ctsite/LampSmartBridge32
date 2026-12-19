# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/lsb_lamp.c"
    INCLUDE_DIRS "include"
    REQUIRES lsb_codec esp_common
    PRIV_REQUIRES lsb_ble lsb_settings json esp_timer esp_hw_support log freertos)
