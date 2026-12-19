# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/lsb_homekit.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_hap_core esp_hap_apple_profiles lsb_lamp lsb_codec lsb_net lsb_ota lsb_settings esp_timer
                  esp_event heap esp_hw_support log freertos)
