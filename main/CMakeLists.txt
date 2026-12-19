# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS "lampsmartbridge32.c"
                       PRIV_REQUIRES lsb_settings lsb_log lsb_net lsb_lamp lsb_web lsb_ota lsb_mqtt lsb_button lsb_homekit
                                     json log esp_timer heap)
