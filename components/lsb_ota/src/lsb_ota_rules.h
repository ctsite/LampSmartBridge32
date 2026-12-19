// SPDX-License-Identifier: GPL-3.0-or-later
//
// Update rules with no ESP-IDF dependency, host-tested in
// test/host/test_ota_rules.c.

#pragma once

#include <stdbool.h>
#include <stddef.h>

// Compare versions ("0.4.1"): <0, 0, >0. Numeric parts compare as numbers;
// a part that isn't a number ends the comparison. A pre-release suffix
// after '-' sorts before the release, and "0.4" equals "0.4.0".
int otar_version_compare(const char *a, const char *b);

// A release's tag as a version: "v0.2.0" reads "0.2.0".
const char *otar_tag_version(const char *tag);

// The release file a build installs: "lampsmartbridge32-<version>-<build>.bin".
// False when it doesn't fit or the version could make another name.
bool otar_asset_name(char *out, size_t len, const char *version, const char *build);

// The Firmware page's "Update source" for a release URL: the host and
// folder without the scheme, a query or the file name
// ("ctsite.github.io/LampSmartBridge32/firmware" for .../firmware/release.json).
void otar_source_name(const char *url, char *out, size_t len);

// The release notes' bullets ("- " or "* " lines), each trimmed and cut
// to line_len - 1 bytes, at most max of them. Returns how many it found.
typedef void (*otar_bullet_cb)(const char *line, void *ctx);
int otar_bullets(const char *body, int max, size_t line_len, otar_bullet_cb cb, void *ctx);
