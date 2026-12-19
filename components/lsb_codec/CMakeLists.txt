# SPDX-License-Identifier: GPL-3.0-or-later
#
# Lamp advertisement codecs. Plain C11 with no ESP-IDF dependency, so the
# host tests in test/host build the same sources.
idf_component_register(SRCS "src/lsb_codec.c"
                            "src/lsb_fanlamp.c"
                            "src/lsb_light.c"
                            "src/lsb_primitives.c"
                            "src/lsb_zhijia.c"
                            "src/lsb_zhimei.c"
                       INCLUDE_DIRS "include")
