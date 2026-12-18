// SPDX-License-Identifier: GPL-3.0-or-later
//
// BLE capture firmware. It logs the advertisements it hears, raw, so the
// commands a lamp's phone app and remote send can be decoded on a computer
// (tools/decode_capture.py). It decodes nothing itself, so a decoding
// mistake never costs a second capture.
//
// Every distinct payload (sender, PDU type and data) is printed once when it
// first appears ("ADV+") and once more when it hasn't been heard for
// QUIET_MS ("ADV-"), with how often and over how long it was heard. That
// shows how long and how often a sender repeats a command without printing
// every copy. Scanning is active and continuous, with no duplicate
// filtering, so scan responses and every repeat are seen.

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"

#define MIN_RSSI    (-80)  // quieter senders are counted, not logged
#define SLOTS       48     // distinct payloads tracked at once
#define QUIET_MS    1500   // a payload not heard for this long is finished
#define HEARTBEAT_S 10
#define MAX_ADV     31

typedef struct {
    bool       used;
    uint32_t   id;
    ble_addr_t addr;
    uint8_t    evt;
    uint8_t    len;
    uint8_t    data[MAX_ADV];
    uint32_t   count;
    int64_t    first_ms;
    int64_t    last_ms;
    int8_t     rssi_max;
} slot_t;

static slot_t            s_slots[SLOTS];
static SemaphoreHandle_t s_lock;
static uint32_t          s_next_id;
static uint32_t          s_heard;
static uint32_t          s_kept;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void print_new(const slot_t *s, int8_t rssi)
{
    char hex[MAX_ADV * 2 + 1];
    for (int i = 0; i < s->len; i++)
        sprintf(&hex[i * 2], "%02x", s->data[i]);
    hex[s->len * 2] = '\0';
    const uint8_t *a = s->addr.val;  // least significant byte first
    printf("ADV+ id=%" PRIu32 " t=%" PRId64 " addr=%u:%02x:%02x:%02x:%02x:%02x:%02x evt=%u rssi=%d data=%s\n",
           s->id, s->first_ms, s->addr.type, a[5], a[4], a[3], a[2], a[1], a[0], s->evt, rssi, hex);
}

static void print_end(const slot_t *s)
{
    printf("ADV- id=%" PRIu32 " n=%" PRIu32 " first=%" PRId64 " last=%" PRId64 " rssi=%d\n",
           s->id, s->count, s->first_ms, s->last_ms, s->rssi_max);
}

static void on_report(const struct ble_gap_disc_desc *d)
{
    s_heard++;
    if (d->rssi == 127 || d->rssi < MIN_RSSI || d->length_data > MAX_ADV)
        return;
    s_kept++;

    int64_t t = now_ms();
    slot_t  fresh, evicted;
    bool    is_new = false, has_evicted = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    slot_t *free_slot = NULL, *oldest = NULL;
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &s_slots[i];
        if (!s->used) {
            if (free_slot == NULL)
                free_slot = s;
            continue;
        }
        if (s->evt == d->event_type && s->len == d->length_data &&
            ble_addr_cmp(&s->addr, &d->addr) == 0 && memcmp(s->data, d->data, s->len) == 0) {
            s->count++;
            s->last_ms = t;
            if (d->rssi > s->rssi_max)
                s->rssi_max = d->rssi;
            xSemaphoreGive(s_lock);
            return;
        }
        if (oldest == NULL || s->last_ms < oldest->last_ms)
            oldest = s;
    }
    if (free_slot == NULL) {
        evicted = *oldest;
        has_evicted = true;
        free_slot = oldest;
    }
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->used = true;
    free_slot->id = ++s_next_id;
    free_slot->addr = d->addr;
    free_slot->evt = d->event_type;
    free_slot->len = d->length_data;
    memcpy(free_slot->data, d->data, d->length_data);
    free_slot->count = 1;
    free_slot->first_ms = free_slot->last_ms = t;
    free_slot->rssi_max = d->rssi;
    fresh = *free_slot;
    is_new = true;
    xSemaphoreGive(s_lock);

    if (has_evicted)
        print_end(&evicted);
    if (is_new)
        print_new(&fresh, d->rssi);
}

static int on_gap_event(struct ble_gap_event *event, void *arg);

static void start_scan(void)
{
    uint8_t own_addr_type;
    int     rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc != 0) {
        printf("ERR address type rc=%d\n", rc);
        return;
    }
    struct ble_gap_disc_params params = {
        .itvl = 0x30,  // 30 ms; window == interval: listen all the time
        .window = 0x30,
        .filter_policy = 0,
        .limited = 0,
        .passive = 0,  // active: also collect scan responses
        .filter_duplicates = 0,
    };
    rc = ble_gap_disc(own_addr_type, BLE_HS_FOREVER, &params, on_gap_event, NULL);
    printf(rc == 0 ? "SCAN started\n" : "ERR scan rc=%d\n", rc);
}

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        on_report(&event->disc);
        break;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        start_scan();
        break;
    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    start_scan();
}

static void on_reset(int reason)
{
    printf("ERR host reset reason=%d\n", reason);
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void flush_task(void *param)
{
    static slot_t done[SLOTS];
    int64_t       next_heartbeat = now_ms() + HEARTBEAT_S * 1000;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        int64_t t = now_ms();
        int     n = 0;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < SLOTS; i++) {
            if (s_slots[i].used && t - s_slots[i].last_ms > QUIET_MS) {
                done[n++] = s_slots[i];
                s_slots[i].used = false;
            }
        }
        int in_use = 0;
        for (int i = 0; i < SLOTS; i++)
            in_use += s_slots[i].used;
        xSemaphoreGive(s_lock);

        for (int i = 0; i < n; i++)
            print_end(&done[i]);
        if (t >= next_heartbeat) {
            printf("HB t=%" PRId64 " heard=%" PRIu32 " kept=%" PRIu32 " open=%d heap=%u\n",
                   t, s_heard, s_kept, in_use, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
            next_heartbeat = t + HEARTBEAT_S * 1000;
        }
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();  // the PHY keeps its calibration here
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    s_lock = xSemaphoreCreateMutex();
    printf("BOOT capture firmware: min_rssi=%d quiet_ms=%d\n", MIN_RSSI, QUIET_MS);

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    xTaskCreate(flush_task, "flush", 4096, NULL, 4, NULL);
    nimble_port_freertos_init(host_task);
}
