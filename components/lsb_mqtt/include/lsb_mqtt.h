// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_mqtt: optional MQTT client with Tasmota-style topics and Home
// Assistant discovery (docs/mqtt.md).

#pragma once

#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LSB_MQTT_OFF = 0,
    LSB_MQTT_CONNECTING,
    LSB_MQTT_CONNECTED,
    LSB_MQTT_ERROR,
} lsb_mqtt_state_t;

// Reads the settings and connects when MQTT is enabled.
esp_err_t lsb_mqtt_start(void);

lsb_mqtt_state_t lsb_mqtt_state(void);
const char *lsb_mqtt_state_name(lsb_mqtt_state_t s);
const char *lsb_mqtt_error(void); // stable code, or NULL

// GET /api/mqtt.
cJSON *lsb_mqtt_config_json(void);
// PUT /api/mqtt: saves and reconnects. On a bad field, err gets the code.
esp_err_t lsb_mqtt_config_put(const cJSON *body, char *err, size_t err_len);
// "mqtt" in /api/bridge.
cJSON *lsb_mqtt_info_json(void);
// The device topic every topic starts from: the one set on the MQTT tab,
// or the default (docs/mqtt.md#topic-names).
void lsb_mqtt_topic(char *out, size_t len);

typedef void (*lsb_mqtt_listener_t)(void *ctx);
void lsb_mqtt_set_listener(lsb_mqtt_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
