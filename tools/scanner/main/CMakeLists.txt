# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS "scanner.c"
                       PRIV_REQUIRES bt nvs_flash esp_timer heap)
