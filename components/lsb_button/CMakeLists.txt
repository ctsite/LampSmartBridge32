# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/lsb_button.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES lsb_settings esp_driver_gpio esp_timer log)
