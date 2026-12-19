# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/lsb_ota.c" "src/lsb_ota_rules.c"
    INCLUDE_DIRS "include"
    REQUIRES json esp_common
    PRIV_REQUIRES lsb_ble lsb_net lsb_settings app_update bootloader_support esp_app_format esp_timer log freertos
                  esp_http_client esp_https_ota mbedtls heap)
