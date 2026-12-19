# SPDX-License-Identifier: GPL-3.0-or-later
#
# Pinned SDK versions. CI and release builds use exactly these: ESP-IDF
# through the espressif/idf container image of this tag (named again in
# .github/workflows/firmware.yml, which checks the two agree), and
# esp-homekit-sdk at this commit. Bump them together, and check the storage
# formats of ESP-IDF and esp-homekit-sdk before a release that changes them.

LSB_IDF_VERSION="v5.5.5"
LSB_HOMEKIT_COMMIT="3b1229f99476cb720f4117a9fd733bb29b0560ab"
