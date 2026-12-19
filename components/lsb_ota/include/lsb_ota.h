// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_ota: firmware updates by upload, with rollback when a new image
// doesn't come up (docs/http-api.md#firmware).

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LSB_OTA_IDLE = 0,
    LSB_OTA_DOWNLOAD, // not used: kept so phase names stay stable
    LSB_OTA_UPLOAD,
    LSB_OTA_VERIFY,
    LSB_OTA_RESTART,
    LSB_OTA_CONFIRM,  // a new image runs and the self-test has not passed yet
    LSB_OTA_DONE,
    LSB_OTA_REJECTED,
} lsb_ota_phase_t;

// Early in boot: notes whether this image is still on trial, and what ran before.
void lsb_ota_boot(void);
// Once the network and Bluetooth are starting: the self-test, when this
// image is on trial.
void lsb_ota_self_test_start(void);

const char *lsb_ota_chip_name(void);   // "ESP32"
const char *lsb_ota_build_name(void);  // "esp32-4mb"
const char *lsb_ota_version(void);

cJSON *lsb_ota_firmware_json(void);    // GET /api/firmware
cJSON *lsb_ota_progress_json(void);    // "ota" in /api/firmware

// An uploaded image, streamed in. err gets the stable error code.
esp_err_t lsb_ota_upload_begin(size_t size, char *err, size_t err_len);
esp_err_t lsb_ota_upload_write(const void *data, size_t len, char *err, size_t err_len);
esp_err_t lsb_ota_upload_end(char *err, size_t err_len); // then the bridge restarts
void lsb_ota_upload_abort(void);

bool lsb_ota_busy(void);

typedef void (*lsb_ota_listener_t)(void *ctx);
void lsb_ota_set_listener(lsb_ota_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
