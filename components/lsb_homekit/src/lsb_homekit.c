// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HAP bridge. Each lamp is a bridged Lightbulb (On, Brightness,
// ColorTemperature within the lamp's range) whose accessory ID comes from
// the lamp's number, which is never reused. Values are the bridge's
// assumed state, pushed as it changes.
//
// HomeKit is set up only when the setting is on, and HAP can't be taken
// down again: turning it off takes effect at the next start.

#include "lsb_homekit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hap.h"
#include "hap_apple_chars.h"
#include "hap_apple_servs.h"
#include "lsb_codec.h"
#include "lsb_lamp.h"
#include "lsb_net.h"
#include "lsb_ota.h"
#include "lsb_settings.h"

static const char *TAG = "hap";

#define DOC "hk"  // {"on": bool}

// HomeKit's colour temperature, in mireds: the SDK allows 50..400 by
// default; warm lamps go to 500 (2000 K), which Home accepts.
#define MIRED_MIN 50
#define MIRED_MAX 500

typedef struct {
    char        uid[LSB_UID_LEN];
    uint16_t    aid;
    hap_acc_t  *acc;
    hap_serv_t *bulb;
    uint32_t    shape;  // what the accessory was built with
} hk_lamp_t;

static hk_lamp_t        *s_lamps[LSB_LAMP_MAX];
static int               s_n;
static SemaphoreHandle_t s_lock;
static QueueHandle_t     s_q;  // uids; "" for the lamp list
static bool              s_started;
static bool              s_hap_init;      // hap_init ran: HAP can't be set up a second time
static const char       *s_error;
static volatile bool     s_pairing_shut;  // HAP closed pairing: 10 minutes passed unpaired

// Internal RAM HomeKit takes: its tasks, sockets and the bridge
// accessory, then each bridged accessory. Measured on a classic ESP32
// without Bluetooth (about 34.5 KB and 2.4 KB), with some room on top.
#define HK_MEM_BASE     (36 * 1024)
#define HK_MEM_PER_LAMP (2560)

static char s_code[11];
static char s_setup_id[5];

// ---- Setting ------------------------------------------------------------------------------

bool lsb_homekit_enabled(void)
{
    cJSON *d = lsb_settings_load_obj(DOC);
    bool on = d && cJSON_IsTrue(cJSON_GetObjectItem(d, "on"));
    cJSON_Delete(d);
    return on;
}

static esp_err_t store_enabled(bool on)
{
    cJSON *d = lsb_settings_load_obj(DOC);
    if (!d) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_DeleteItemFromObject(d, "on");
    cJSON_AddBoolToObject(d, "on", on);
    esp_err_t err = lsb_settings_save(DOC, d);
    cJSON_Delete(d);
    return err;
}

// ---- Setup code ---------------------------------------------------------------------------

static bool code_ok(const char d[8])
{
    bool same = true;
    for (int i = 1; i < 8; i++) {
        same &= d[i] == d[0];
    }
    return !same && memcmp(d, "12345678", 8) != 0 && memcmp(d, "87654321", 8) != 0;
}

// Made once per bridge and kept in the fctry partition, so it outlives
// "erase all settings".
static void load_codes(void)
{
    if (lsb_fctry_get_str("hk_code", s_code, sizeof(s_code)) && strlen(s_code) == 10 &&
        lsb_fctry_get_str("hk_id", s_setup_id, sizeof(s_setup_id)) && strlen(s_setup_id) == 4) {
        return;
    }
    char d[8];
    do {
        for (int i = 0; i < 8; i++) {
            d[i] = (char)('0' + esp_random() % 10);
        }
    } while (!code_ok(d));
    snprintf(s_code, sizeof(s_code), "%.3s-%.2s-%.3s", d, d + 3, d + 5);
    static const char alnum[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (int i = 0; i < 4; i++) {
        s_setup_id[i] = alnum[esp_random() % 36];
    }
    s_setup_id[4] = '\0';
    if (lsb_fctry_set_str("hk_code", s_code) != ESP_OK || lsb_fctry_set_str("hk_id", s_setup_id) != ESP_OK) {
        ESP_LOGE(TAG, "HomeKit setup code could not be stored; it will change at the next start");
    }
    ESP_LOGI(TAG, "New HomeKit setup code made for this bridge");
}

// ---- Mapping ------------------------------------------------------------------------------

static uint32_t mireds_of(uint16_t k)
{
    uint32_t m = k ? (1000000u + k / 2) / k : 0;
    return m < MIRED_MIN ? MIRED_MIN : m > MIRED_MAX ? MIRED_MAX : m;
}

static uint16_t aid_of(const char *uid)
{
    // "l1" is accessory 2: the bridge itself is 1.
    long n = strtol(uid + 1, NULL, 10);
    return n > 0 && n < 65000 ? (uint16_t)(n + 1) : 0;
}

static uint32_t fnv(uint32_t h, const void *data, size_t n)
{
    const uint8_t *p = data;
    while (n--) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

// What the accessory is built from: its name and colour range.
static uint32_t shape_of(const lsb_lamp_t *l)
{
    uint32_t h = 2166136261u;
    h = fnv(h, l->name, strlen(l->name));
    h = fnv(h, &l->ct_min_k, sizeof(l->ct_min_k));
    h = fnv(h, &l->ct_max_k, sizeof(l->ct_max_k));
    h = fnv(h, &l->codec, sizeof(l->codec));
    return h | 1u;
}

// ---- Callbacks ----------------------------------------------------------------------------

static int identify(hap_acc_t *ha)
{
    (void)ha;
    ESP_LOGI(TAG, "Identify requested");
    return HAP_SUCCESS;
}

// The lamp a service belongs to, if it is still on the bridge.
static bool uid_of(void *serv_priv, char uid[LSB_UID_LEN])
{
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_n && !found; i++) {
        if (s_lamps[i] == serv_priv) {
            strlcpy(uid, s_lamps[i]->uid, LSB_UID_LEN);
            found = true;
        }
    }
    xSemaphoreGive(s_lock);
    return found;
}

// One write from the Home app (several characteristics at once) is one
// lamp command. A colour or brightness change for a lamp that is off,
// without "on" beside it, is taken but not sent: Home changes those on an
// off light without meaning to turn it on.
static int write_bulb(hap_write_data_t w[], int count, void *serv_priv, void *write_priv)
{
    (void)write_priv;
    char uid[LSB_UID_LEN];
    lsb_lamp_t *l = uid_of(serv_priv, uid) ? malloc(sizeof(*l)) : NULL;
    esp_err_t err = l && lsb_lamp_find(uid, l) ? ESP_OK : ESP_ERR_NOT_FOUND;
    lsb_lamp_cmd_t c = {.on = -1};
    for (int i = 0; err == ESP_OK && i < count; i++) {
        const char *uuid = hap_char_get_type_uuid(w[i].hc);
        if (!strcmp(uuid, HAP_CHAR_UUID_ON)) {
            c.on = w[i].val.b ? 1 : 0;
        } else if (!strcmp(uuid, HAP_CHAR_UUID_BRIGHTNESS)) {
            if (w[i].val.i <= 0) {
                c.on = 0;
            } else {
                c.brightness = w[i].val.i > 100 ? 100 : w[i].val.i;
            }
        } else if (!strcmp(uuid, HAP_CHAR_UUID_COLOR_TEMPERATURE)) {
            c.ct_k = w[i].val.u ? (int)((1000000u + w[i].val.u / 2) / w[i].val.u) : 0;
        }
    }
    if (err == ESP_OK) {
        if (c.on == 0) {
            c.brightness = c.ct_k = 0;
        }
        bool send = c.on >= 0 || ((c.brightness || c.ct_k) && l->state.on);
        if (send) {
            err = lsb_lamp_command(uid, &c, NULL);
        }
    }
    free(l);
    for (int i = 0; i < count; i++) {
        if (err == ESP_OK) {
            hap_char_update_val(w[i].hc, &w[i].val);
            *(w[i].status) = HAP_STATUS_SUCCESS;
        } else {
            *(w[i].status) = err == ESP_ERR_NOT_SUPPORTED ? HAP_STATUS_VAL_INVALID : HAP_STATUS_COMM_ERR;
        }
    }
    return err == ESP_OK ? HAP_SUCCESS : HAP_FAIL;
}

// ---- Accessories --------------------------------------------------------------------------

static void set_bool(hap_serv_t *s, const char *uuid, bool v)
{
    hap_char_t *hc = s ? hap_serv_get_char_by_uuid(s, uuid) : NULL;
    const hap_val_t *cur = hc ? hap_char_get_val(hc) : NULL;
    if (hc && (!cur || cur->b != v)) {
        hap_val_t val = {.b = v};
        hap_char_update_val(hc, &val);
    }
}

static void set_int(hap_serv_t *s, const char *uuid, int v)
{
    hap_char_t *hc = s ? hap_serv_get_char_by_uuid(s, uuid) : NULL;
    const hap_val_t *cur = hc ? hap_char_get_val(hc) : NULL;
    if (hc && (!cur || cur->i != v)) {
        hap_val_t val = {.i = v};
        hap_char_update_val(hc, &val);
    }
}

static void set_u32(hap_serv_t *s, const char *uuid, uint32_t v)
{
    hap_char_t *hc = s ? hap_serv_get_char_by_uuid(s, uuid) : NULL;
    const hap_val_t *cur = hc ? hap_char_get_val(hc) : NULL;
    if (hc && (!cur || cur->u != v)) {
        hap_val_t val = {.u = v};
        hap_char_update_val(hc, &val);
    }
}

static int brightness_of(const lsb_lamp_t *l)
{
    int b = l->state.brightness;
    return b < 1 ? 100 : b > 100 ? 100 : b;
}

static uint16_t ct_of(const lsb_lamp_t *l)
{
    uint16_t k = l->state.ct_k;
    if (k < l->ct_min_k || k > l->ct_max_k) {
        k = (uint16_t)((l->ct_min_k + l->ct_max_k) / 2);
    }
    return k;
}

static bool build(hk_lamp_t *h, const lsb_lamp_t *l)
{
    char serial[24];  // HAP copies the strings
    uint8_t mac[6];
    lsb_net_base_mac(mac);
    snprintf(serial, sizeof(serial), "%02X%02X%02X-%s", mac[3], mac[4], mac[5], l->uid);
    const lsb_codec_info_t *ci = lsb_codec_info(l->codec);
    hap_acc_cfg_t cfg = {
        .name = (char *)l->name,
        .manufacturer = "LampSmartBridge32",
        .model = (char *)(ci ? ci->name : "lamp"),
        .serial_num = serial,
        .fw_rev = (char *)lsb_ota_version(),
        .hw_rev = NULL,
        .pv = "1.1.0",
        .cid = HAP_CID_LIGHTING,
        .identify_routine = identify,
    };
    h->acc = hap_acc_create(&cfg);
    if (!h->acc) {
        return false;
    }
    h->bulb = hap_serv_lightbulb_create(l->state.on);
    if (!h->bulb) {
        hap_acc_delete(h->acc);
        h->acc = NULL;
        return false;
    }
    hap_serv_add_char(h->bulb, hap_char_name_create((char *)l->name));
    hap_serv_add_char(h->bulb, hap_char_brightness_create(brightness_of(l)));
    hap_char_t *ct = hap_char_color_temperature_create(mireds_of(ct_of(l)));
    if (ct) {
        hap_char_int_set_constraints(ct, (int)mireds_of(l->ct_max_k), (int)mireds_of(l->ct_min_k), 1);
        hap_serv_add_char(h->bulb, ct);
    }
    hap_serv_set_priv(h->bulb, h);
    hap_serv_set_write_cb(h->bulb, write_bulb);
    hap_acc_add_serv(h->acc, h->bulb);
    h->shape = shape_of(l);
    return true;
}

static hk_lamp_t *find_by_uid(const char *uid)
{
    for (int i = 0; i < s_n; i++) {
        if (strcmp(s_lamps[i]->uid, uid) == 0) {
            return s_lamps[i];
        }
    }
    return NULL;
}

static void add_lamp(const lsb_lamp_t *l)
{
    uint16_t aid = aid_of(l->uid);
    if (!aid || s_n >= LSB_LAMP_MAX || find_by_uid(l->uid)) {
        return;
    }
    hk_lamp_t *h = calloc(1, sizeof(*h));
    if (!h) {
        return;
    }
    strlcpy(h->uid, l->uid, sizeof(h->uid));
    h->aid = aid;
    if (!build(h, l)) {
        free(h);
        ESP_LOGW(TAG, "%s: no memory for its accessory", l->name);
        return;
    }
    hap_add_bridged_accessory(h->acc, h->aid);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_lamps[s_n++] = h;
    xSemaphoreGive(s_lock);
}

static void remove_at(int i)
{
    hk_lamp_t *h = s_lamps[i];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_lamps[i] = s_lamps[--s_n];
    hap_remove_bridged_accessory(h->acc);
    hap_acc_delete(h->acc);
    free(h);
    xSemaphoreGive(s_lock);
}

// A new name or colour range: the accessory is made again under the same ID.
static void rebuild(hk_lamp_t *h, const lsb_lamp_t *l)
{
    ESP_LOGI(TAG, "%s: accessory updated", l->name);
    hap_remove_bridged_accessory(h->acc);
    hap_acc_delete(h->acc);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = build(h, l);
    xSemaphoreGive(s_lock);
    if (ok) {
        hap_add_bridged_accessory(h->acc, h->aid);
    }
}

static void push_state(hk_lamp_t *h, const lsb_lamp_t *l)
{
    set_bool(h->bulb, HAP_CHAR_UUID_ON, l->state.on);
    set_int(h->bulb, HAP_CHAR_UUID_BRIGHTNESS, brightness_of(l));
    set_u32(h->bulb, HAP_CHAR_UUID_COLOR_TEMPERATURE, mireds_of(ct_of(l)));
}

static void sync_lamps(lsb_lamp_t *l)
{
    for (int i = 0; i < s_n;) {
        if (!lsb_lamp_find(s_lamps[i]->uid, l)) {
            ESP_LOGI(TAG, "Accessory %u removed", s_lamps[i]->aid);
            remove_at(i);
        } else {
            i++;
        }
    }
    for (int i = 0; lsb_lamp_get(i, l); i++) {
        if (!find_by_uid(l->uid)) {
            add_lamp(l);
            ESP_LOGI(TAG, "%s added as accessory %u", l->name, aid_of(l->uid));
        }
    }
}

static void hap_task(void *arg)
{
    (void)arg;
    char uid[LSB_UID_LEN];
    lsb_lamp_t *l = malloc(sizeof(*l));
    while (l && xQueueReceive(s_q, uid, portMAX_DELAY) == pdTRUE) {
        if (!uid[0]) {
            sync_lamps(l);
            continue;
        }
        hk_lamp_t *h = find_by_uid(uid);
        if (!h || !lsb_lamp_find(uid, l)) {
            // A lamp the accessories don't know yet, or one just removed.
            sync_lamps(l);
            continue;
        }
        if (shape_of(l) != h->shape) {
            rebuild(h, l);
        }
        push_state(h, l);
    }
    vTaskDelete(NULL);
}

// Called from the lamp tasks and from Bluetooth's host task: only queue.
static void on_lamp(const char *uid, void *ctx)
{
    (void)ctx;
    char item[LSB_UID_LEN] = "";
    if (uid) {
        strlcpy(item, uid, sizeof(item));
    }
    xQueueSend(s_q, item, 0);
}

static void mdns_again(void *arg)
{
    (void)arg;
    lsb_net_mdns_refresh();
}

// HAP accepts pair setup for 10 minutes after it starts, as its spec
// asks, then stops announcing itself. Showing the pairing code opens it
// again (lsb_homekit_status).
static void on_hap_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == HAP_EVENT_PAIRING_MODE_TIMED_OUT) {
        s_pairing_shut = true;
        ESP_LOGI(TAG, "HomeKit pairing closed after 10 minutes; showing the pairing code opens it again");
    }
}

// ---- Start --------------------------------------------------------------------------------

static esp_err_t hk_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (s_hap_init) {
        // An earlier start failed after HAP was set up; only a restart
        // gives it a clean state.
        s_error = "failed";
        return ESP_ERR_INVALID_STATE;
    }
    size_t need = HK_MEM_BASE + HK_MEM_PER_LAMP * (size_t)lsb_lamp_count();
    size_t free_now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (free_now < need) {
        ESP_LOGE(TAG, "Not enough memory to start HomeKit (%u bytes free, %u needed)", (unsigned)free_now,
                 (unsigned)need);
        s_error = "no_memory";
        return ESP_ERR_NO_MEM;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_q) {
        s_q = xQueueCreate(24, LSB_UID_LEN);
    }
    if (!s_lock || !s_q) {
        s_error = "no_memory";
        return ESP_ERR_NO_MEM;
    }
    load_codes();

    hap_cfg_t cfg;
    hap_get_config(&cfg);
    cfg.unique_param = UNIQUE_NONE;
    cfg.max_event_notif_chars = 16;
    cfg.task_stack_size = 6144;
    hap_set_config(&cfg);
    s_hap_init = true;
    s_error = "failed";
    if (hap_init(HAP_TRANSPORT_WIFI) != HAP_SUCCESS) {
        ESP_LOGE(TAG, "HomeKit failed to start");
        return ESP_FAIL;
    }

    static char serial[13];
    uint8_t mac[6];
    lsb_net_base_mac(mac);
    snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    hap_acc_cfg_t bridge = {
        .name = (char *)lsb_net_display_name(),
        .manufacturer = "LampSmartBridge32",
        .model = "LampSmartBridge32",
        .serial_num = serial,
        .fw_rev = (char *)lsb_ota_version(),
        .hw_rev = NULL,
        .pv = "1.1.0",
        .cid = HAP_CID_BRIDGE,
        .identify_routine = identify,
    };
    hap_acc_t *acc = hap_acc_create(&bridge);
    if (!acc) {
        return ESP_ERR_NO_MEM;
    }
    hap_add_accessory(acc);

    lsb_lamp_t *l = malloc(sizeof(*l));
    for (int i = 0; l && lsb_lamp_get(i, l); i++) {
        add_lamp(l);
    }
    free(l);

    hap_set_setup_code(s_code);
    hap_set_setup_id(s_setup_id);
    if (hap_start() != HAP_SUCCESS) {
        ESP_LOGE(TAG, "HomeKit failed to start");
        return ESP_FAIL;
    }
    s_started = true;
    s_error = NULL;
    lsb_net_mdns_refresh();
    // HAP renames the mDNS host as its services come up; take it back
    // once more after they settle.
    const esp_timer_create_args_t t = {.callback = mdns_again, .name = "lsb_hap_mdns"};
    esp_timer_handle_t timer;
    if (esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_once(timer, 3000000);
    }
    xTaskCreate(hap_task, "lsb_hap", 4096, NULL, 4, NULL);
    esp_event_handler_register(HAP_EVENT, HAP_EVENT_PAIRING_MODE_TIMED_OUT, on_hap_event, NULL);
    lsb_lamp_add_listener(on_lamp, NULL);
    // A lamp may have changed while its accessory was being built.
    on_lamp(NULL, NULL);
    for (int i = 0; i < s_n; i++) {
        on_lamp(s_lamps[i]->uid, NULL);
    }
    ESP_LOGI(TAG, "HomeKit bridge started with %d lamps, %d controllers paired", s_n,
             hap_get_paired_controller_count());
    return ESP_OK;
}

// ---- API ----------------------------------------------------------------------------------

void lsb_homekit_boot(void)
{
    if (lsb_homekit_enabled()) {
        hk_start();
    } else {
        ESP_LOGI(TAG, "HomeKit is off");
    }
}

esp_err_t lsb_homekit_set_enabled(bool on, bool *restart)
{
    *restart = false;
    esp_err_t err = store_enabled(on);
    if (err != ESP_OK) {
        return err;
    }
    if (on) {
        ESP_LOGI(TAG, "HomeKit turned on");
        hk_start();  // a failure shows in the status; the setting stays
        return ESP_OK;
    }
    ESP_LOGI(TAG, "HomeKit turned off%s", s_hap_init ? "; the bridge restarts" : "");
    s_error = NULL;
    *restart = s_hap_init;
    return ESP_OK;
}

void lsb_homekit_status(lsb_homekit_status_t *out, bool open_pairing)
{
    memset(out, 0, sizeof(*out));
    out->enabled = lsb_homekit_enabled();
    out->running = s_started;
    out->error = out->enabled && !s_started ? s_error : NULL;
    if (!s_started) {
        return;
    }
    out->controllers = hap_get_paired_controller_count();
    strlcpy(out->code, s_code, sizeof(out->code));
    char *uri = esp_hap_get_setup_payload(s_code, s_setup_id, false, HAP_CID_BRIDGE);
    if (uri) {
        strlcpy(out->setup_uri, uri, sizeof(out->setup_uri));
        free(uri);
    }
    if (open_pairing && s_pairing_shut && out->controllers == 0) {
        s_pairing_shut = false;
        hap_pair_setup_re_enable();
        ESP_LOGI(TAG, "HomeKit pairing open again for 10 minutes");
    }
}

// HomeKit lists no pairings to remove one by one: its controllers are the
// people of the home, which the Home app manages.
esp_err_t lsb_homekit_unpair(int *removed)
{
    *removed = 0;
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    *removed = hap_get_paired_controller_count();
    ESP_LOGW(TAG, "Removing %d HomeKit pairings from the settings page; the bridge restarts", *removed);
    lsb_sys_set_restart_reason("homekit_reset");
    return hap_reset_pairings() == HAP_SUCCESS ? ESP_OK : ESP_FAIL;
}
