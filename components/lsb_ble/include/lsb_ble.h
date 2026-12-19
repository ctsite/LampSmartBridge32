// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_ble: the Bluetooth side of the bridge, on NimBLE. It sends raw
// advertisements, one at a time, and scans for the advertisements of the
// lamps' apps and remotes. It knows nothing about lamps: lsb_lamp builds
// what is sent and makes sense of what is heard.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LSB_BLE_ADV_MAX 31

typedef struct {
    uint8_t addr[6];   // most significant byte first, as usually written
    uint8_t addr_type;
    uint8_t evt;       // PDU type as NimBLE reports it (BLE_HCI_ADV_RPT_EVTYPE_*)
    int8_t  rssi;
    uint8_t len;
    uint8_t data[LSB_BLE_ADV_MAX];
} lsb_ble_adv_t;

// Runs in the NimBLE host task for every advertisement heard: keep it short.
typedef void (*lsb_ble_rx_cb)(const lsb_ble_adv_t *adv, void *ctx);

// Start the controller and the host, then scan. NVS must be up.
esp_err_t lsb_ble_start(lsb_ble_rx_cb cb, void *ctx);

// The host has synced with the controller: sending works.
bool lsb_ble_ready(void);

// Advertise `data` (complete advertising data, Flags AD included) as a
// non-connectable advertisement every `interval_ms` for `air_ms`. Blocks
// until done. Scanning pauses meanwhile. One caller at a time.
esp_err_t lsb_ble_send(const uint8_t *data, size_t len, uint16_t air_ms, uint16_t interval_ms);

// Listening more closely, for the Listen view: a higher scan duty.
void lsb_ble_set_listen(bool on);

typedef struct {
    uint32_t sent;   // advertisements sent (commands, not air packets)
    uint32_t heard;  // advertisements heard
    uint32_t errors; // sends that failed
} lsb_ble_stats_t;

void lsb_ble_stats(lsb_ble_stats_t *out);

#ifdef __cplusplus
}
#endif
