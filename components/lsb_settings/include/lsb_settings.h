// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_settings: settings as JSON documents in NVS, one per area and one per
// lamp, that survive both upgrades and downgrades:
//
// - A version reads the keys it knows and ignores the rest.
// - When it saves, it changes only its own keys and writes every other key
//   back as it found it. So callers always load a document, edit the
//   parsed tree, and save that tree; never build a document from scratch
//   over an existing one.
// - Keys are only ever added. A missing key takes its default.
//
// Document keys (NVS keys, at most 15 characters, permanent):
//   net    Wi-Fi network              ui     UI language, time zone
//   setup  setup progress             admin  admin password hash
//   mqtt   MQTT settings              lamps  the next lamp number
//   l<n>   one lamp each (l1, l2..)   lstate the lamps' assumed state
//   hk     HomeKit on or off

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "lsb_settings_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t lsb_settings_init(void);

// The parsed document, or NULL when it doesn't exist. Caller frees.
cJSON *lsb_settings_load(const char *key);

// Like lsb_settings_load, but an empty object when the document doesn't
// exist. NULL only when a stored document can't be parsed: the caller must
// then leave it alone rather than overwrite it.
cJSON *lsb_settings_load_obj(const char *key);

esp_err_t lsb_settings_save(const char *key, const cJSON *doc);
esp_err_t lsb_settings_erase(const char *key);
// Erase the whole nvs partition: every setting, the Wi-Fi driver's data
// and the HomeKit pairings. fctry stays. Holds the settings lock
// afterwards, so nothing is written before the caller restarts.
esp_err_t lsb_settings_erase_all(void);
bool lsb_settings_exists(const char *key);

// Visit every stored document key starting with `prefix` ("" for all).
typedef void (*lsb_settings_key_cb)(const char *key, void *ctx);
void lsb_settings_foreach(const char *prefix, lsb_settings_key_cb cb, void *ctx);

// Convenience for one field of one document.
bool lsb_settings_get_str(const char *key, const char *field, char *out, size_t len);
esp_err_t lsb_settings_set_str(const char *key, const char *field, const char *value); // NULL removes

// ---- System records (not settings) --------------------------------------

// Incremented at every start by lsb_settings_init().
uint32_t lsb_sys_boot_count(void);

// Record why the firmware is about to restart itself, so the next start
// can tell an update from a crash. The chip reports every deliberate
// restart only as a software reset.
void lsb_sys_set_restart_reason(const char *reason);

// The reason recorded before this start ("" when none), read once at init.
const char *lsb_sys_recorded_restart_reason(void);

// Why this start happened: the recorded reason, else the chip's own
// (power_on, reset_button, restart, crash, watchdog, brownout, unknown).
const char *lsb_sys_restart_reason(void);

// Small persistent values for the firmware's own bookkeeping (OTA
// self-test, previous version, restart reason). Not settings.
esp_err_t lsb_sys_set_str(const char *key, const char *value);
bool lsb_sys_get_str(const char *key, char *out, size_t len);

// ---- Factory data: the HomeKit setup code in the "fctry" partition ----
// Kept through "erase all settings"; gone only when the flash is erased.

bool lsb_fctry_get_str(const char *key, char *out, size_t len);
esp_err_t lsb_fctry_set_str(const char *key, const char *value);

#ifdef __cplusplus
}
#endif
