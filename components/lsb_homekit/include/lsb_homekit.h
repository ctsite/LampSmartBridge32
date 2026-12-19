// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_homekit: the HAP bridge, one Lightbulb accessory per lamp. Off
// unless turned on in setup or the settings; while off, HomeKit is never
// set up at all.

#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool        enabled;      // the setting
    bool        running;
    const char *error;        // NULL, "no_memory" or "failed": enabled but not running
    int         controllers;  // paired HomeKit controllers
    char        code[11];     // "123-45-678", while running
    char        setup_uri[24];// "X-HM://…", while running
} lsb_homekit_status_t;

// At boot, after the lamps and the network: starts HomeKit when the
// setting is on.
void lsb_homekit_boot(void);

bool lsb_homekit_enabled(void);

// Stores the setting. On: HomeKit starts now (an error in the status if it
// can't; the setting stays). Off: *restart is set when HomeKit was running,
// since only a restart stops it; the caller restarts the bridge.
esp_err_t lsb_homekit_set_enabled(bool on, bool *restart);

// With open_pairing, a bridge with no controller that HomeKit stopped
// announcing (10 minutes after it started) is open to pairing again.
void lsb_homekit_status(lsb_homekit_status_t *out, bool open_pairing);

// Forget every controller and the bridge's HomeKit identity; the HomeKit
// core restarts the bridge about a second later. ESP_ERR_INVALID_STATE
// while HomeKit isn't running.
esp_err_t lsb_homekit_unpair(int *removed);

#ifdef __cplusplus
}
#endif
