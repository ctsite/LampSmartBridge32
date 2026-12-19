// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_web: the web UI, the JSON API and the WebSocket on port 80
// (docs/http-api.md).

#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t lsb_web_start(void);

// The admin password was cleared (button hold): end every session.
void lsb_web_end_sessions(void);

#ifdef __cplusplus
}
#endif
