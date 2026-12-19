# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/lsb_mqtt.c" "src/lsb_mqtt_rules.c"
    INCLUDE_DIRS "include"
    REQUIRES json esp_common
    PRIV_REQUIRES esp-tls lsb_lamp lsb_codec lsb_net lsb_settings mqtt esp_timer esp_system log freertos)
