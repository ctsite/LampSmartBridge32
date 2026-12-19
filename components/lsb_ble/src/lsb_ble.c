// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sending and scanning on NimBLE (lsb_ble.h).
//
// The lamps listen for non-connectable advertisements, so a command is an
// advertisement held on air for a while; nothing connects. Scanning is
// passive (the lamps' apps and remotes send no scan responses worth having)
// and at a modest duty, because the radio is shared with Wi-Fi. It pauses
// while a command goes out.

#include "lsb_ble.h"

#include <string.h>

#include "esp_bt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

static const char *TAG = "ble";

// Scan interval and window, in 0.625 ms units.
#define SCAN_ITVL         0x60  // 60 ms
#define SCAN_WINDOW       0x20  // 20 ms: a third of the time
#define LISTEN_ITVL       0x40  // 40 ms
#define LISTEN_WINDOW     0x30  // 30 ms: three quarters of the time
// Bluetooth 4.2 asks non-connectable advertising for at least 100 ms
// between events; most controllers, the ESP32's included, take less, and
// the lamps' apps send faster. Fall back when the controller refuses.
#define ADV_ITVL_MIN      0x20
#define ADV_ITVL_STRICT   0xA0

static lsb_ble_rx_cb     s_cb;
static void             *s_ctx;
static volatile bool     s_synced;
static volatile bool     s_sending;
static volatile bool     s_listen;
static bool              s_short_itvl_ok = true;
static uint8_t           s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static SemaphoreHandle_t s_lock;  // one send or scan change at a time
static volatile uint32_t s_sent, s_heard, s_errors;

static int gap_event(struct ble_gap_event *ev, void *arg);

static void scan_start(void)
{
    if (!s_synced || s_sending)
        return;
    struct ble_gap_disc_params p = {
        .itvl = s_listen ? LISTEN_ITVL : SCAN_ITVL,
        .window = s_listen ? LISTEN_WINDOW : SCAN_WINDOW,
        .filter_policy = 0,
        .limited = 0,
        .passive = 1,
        .filter_duplicates = 0,  // every copy: repeats carry no new data, but timing matters
    };
    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY)
        ESP_LOGW(TAG, "Scanning didn't start (rc=%d)", rc);
}

static void scan_stop(void)
{
    if (ble_gap_disc_active())
        ble_gap_disc_cancel();
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
        const struct ble_gap_disc_desc *d = &ev->disc;
        s_heard++;
        if (s_cb == NULL || d->length_data > LSB_BLE_ADV_MAX)
            return 0;
        lsb_ble_adv_t a;
        for (int i = 0; i < 6; i++)
            a.addr[i] = d->addr.val[5 - i];  // NimBLE keeps it least significant byte first
        a.addr_type = d->addr.type;
        a.evt = d->event_type;
        a.rssi = d->rssi;
        a.len = d->length_data;
        memcpy(a.data, d->data, d->length_data);
        s_cb(&a, s_ctx);
        return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        // Scans run forever: this is the controller stopping one.
        scan_start();
        return 0;
    default:
        return 0;
    }
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0)
        rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0)
        ESP_LOGE(TAG, "No usable Bluetooth address (rc=%d)", rc);
    uint8_t addr[6] = {0};
    ble_hs_id_copy_addr(s_own_addr_type, addr, NULL);
    ESP_LOGI(TAG, "Bluetooth ready, address %02X:%02X:%02X:%02X:%02X:%02X", addr[5], addr[4], addr[3], addr[2],
             addr[1], addr[0]);
    s_synced = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    scan_start();
    xSemaphoreGive(s_lock);
}

static void on_reset(int reason)
{
    s_synced = false;
    ESP_LOGW(TAG, "Bluetooth host reset (reason %d)", reason);
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t lsb_ble_start(lsb_ble_rx_cb cb, void *ctx)
{
    s_cb = cb;
    s_ctx = ctx;
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL)
        return ESP_ERR_NO_MEM;
#if CONFIG_IDF_TARGET_ESP32
    // Bluetooth Classic is never used: give its controller memory back.
    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
#endif
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth didn't start: %s", esp_err_to_name(err));
        return err;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

bool lsb_ble_ready(void)
{
    return s_synced;
}

static int adv_start(uint16_t itvl)
{
    struct ble_gap_adv_params p = {
        .conn_mode = BLE_GAP_CONN_MODE_NON,
        .disc_mode = BLE_GAP_DISC_MODE_NON,
        .itvl_min = itvl,
        .itvl_max = itvl,
        .channel_map = 0,  // all three advertising channels
    };
    return ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
}

esp_err_t lsb_ble_send(const uint8_t *data, size_t len, uint16_t air_ms, uint16_t interval_ms)
{
    if (len == 0 || len > LSB_BLE_ADV_MAX || air_ms == 0)
        return ESP_ERR_INVALID_ARG;
    if (!s_synced)
        return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_sending = true;
    scan_stop();

    uint32_t itvl = (uint32_t)interval_ms * 8 / 5;
    if (itvl < ADV_ITVL_MIN)
        itvl = ADV_ITVL_MIN;
    if (!s_short_itvl_ok && itvl < ADV_ITVL_STRICT)
        itvl = ADV_ITVL_STRICT;

    int rc = ble_gap_adv_set_data(data, (int)len);
    if (rc == 0) {
        rc = adv_start((uint16_t)itvl);
        if (rc != 0 && itvl < ADV_ITVL_STRICT && s_short_itvl_ok) {
            ESP_LOGW(TAG, "The controller refused a %u ms advertising interval (rc=%d); using 100 ms",
                     (unsigned)(itvl * 5 / 8), rc);
            s_short_itvl_ok = false;
            rc = adv_start(ADV_ITVL_STRICT);
        }
    }
    if (rc == 0) {
        // The bridge times the advertisement itself: NimBLE's own duration
        // timer (ble_gap_timer) only runs when a connection role is built
        // in, so with broadcaster + observer an advertisement started with
        // a duration never ends.
        vTaskDelay(pdMS_TO_TICKS(air_ms));
        rc = ble_gap_adv_stop();
        if (rc == BLE_HS_EALREADY)
            rc = 0;
    }

    s_sending = false;
    scan_start();
    xSemaphoreGive(s_lock);

    if (rc != 0) {
        s_errors++;
        ESP_LOGW(TAG, "Sending failed (rc=%d)", rc);
        return ESP_FAIL;
    }
    s_sent++;
    return ESP_OK;
}

void lsb_ble_set_listen(bool on)
{
    if (s_lock == NULL || s_listen == on)
        return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_listen = on;
    if (s_synced && !s_sending) {
        scan_stop();
        scan_start();
    }
    xSemaphoreGive(s_lock);
}

void lsb_ble_stats(lsb_ble_stats_t *out)
{
    out->sent = s_sent;
    out->heard = s_heard;
    out->errors = s_errors;
}
