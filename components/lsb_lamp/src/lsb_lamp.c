// SPDX-License-Identifier: GPL-3.0-or-later
//
// The lamps, their commands and their assumed state (lsb_lamp.h).
//
// One task sends everything, one advertisement at a time: pairing first,
// then one-off commands (pair, unpair, the first half of a blink), then
// each lamp's waiting light changes in turn. A lamp's light changes are
// kept as one pending set, so a newer brightness replaces one not yet
// sent, and after each command the lamp is left alone for its codec's
// hold time, as the reference implementation does, before the next.
//
// What the bridge hears is handled in the Bluetooth host task: decoded,
// counted once however often the sender repeats it, and applied to the
// lamp it controls.
//
// Settings documents: "lamps" ({"next": n}) and one per lamp, keyed by
// its uid ("l1", "l2", ...). The assumed state is kept in "lstate", saved
// a while after it last changed.

#include "lsb_lamp.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lsb_ble.h"
#include "lsb_settings.h"

static const char *TAG = "lamp";

#define STATE_SAVE_DELAY_MS 15000
#define REPEAT_WINDOW_MS    2500   // copies of one advertisement within this count once
#define RECENT_SLOTS        8
#define BLINK_OFF_MS        1500
#define PAIR_AIR_MS         250
#define PAIR_GAP_MS         100
#define TEST_AIR_MS         400
#define DEFAULT_CT_MIN_K    2700
#define DEFAULT_CT_MAX_K    6500
#define LISTENERS           4
// An ID every codec can carry (16 bits for the oldest ones), as the
// reference implementation picks them.
#define RANDOM_ID_MIN       0x0100
#define RANDOM_ID_MAX       0xFFF5

typedef enum {
    SP_PAIR = 1,
    SP_UNPAIR,
    SP_BLINK,
} special_t;

typedef struct {
    char    uid[LSB_UID_LEN];
    uint8_t op;
} special_item_t;

typedef struct {
    lsb_lamp_t l;
    uint8_t    tx_count;
    uint8_t    seed;
    // Light changes not sent yet.
    bool       p_power, p_on;
    bool       p_bri;
    uint8_t    bri;
    bool       p_ct;
    uint16_t   ct;
    bool       p_night;
    int64_t    hold_until_ms;
} slot_t;

static SemaphoreHandle_t s_mx;
static TaskHandle_t      s_task;
static QueueHandle_t     s_special;
static slot_t            s_lamps[LSB_LAMP_MAX];
static int               s_n;
static int               s_rr;  // round-robin position for light changes
static bool              s_state_dirty;
static int64_t           s_state_save_at;
static lsb_lamp_stats_t  s_stats;

static struct {
    lsb_lamp_listener_t cb;
    void               *ctx;
} s_listeners[LISTENERS];

static struct {
    lsb_pairing_t p;
    uint8_t       tx[LSB_CODEC_COUNT];
    int64_t       end_ms;
    int           next;
    int           test_codec;    // -1: no test running
    int           test_stage;    // 1: send off, 2: send on at test_on_at
    int64_t       test_on_at;
} s_pair = {.test_codec = -1};

static struct {
    bool        on;
    int64_t     end_ms;
    lsb_heard_t heard[LSB_HEARD_MAX];
    int         n_heard;
    lsb_raw_t   raw[LSB_RAW_MAX];
    int         n_raw;
} s_listen;

static struct {
    uint8_t len;
    uint8_t data[31];
    int64_t ms;
} s_recent[RECENT_SLOTS];
static int s_recent_next;

// ---------------------------------------------------------------- helpers

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void lock(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_mx);
}

static void wake(void)
{
    if (s_task)
        xTaskNotifyGive(s_task);
}

static void notify(const char *uid)
{
    for (int i = 0; i < LISTENERS; i++)
        if (s_listeners[i].cb)
            s_listeners[i].cb(uid, s_listeners[i].ctx);
}

const char *lsb_source_name(lsb_source_t s)
{
    switch (s) {
    case LSB_SRC_BRIDGE: return "bridge";
    case LSB_SRC_APP: return "app";
    case LSB_SRC_REMOTE: return "remote";
    default: return NULL;
    }
}

static lsb_source_t source_from_name(const char *s)
{
    if (s == NULL)
        return LSB_SRC_NONE;
    if (strcmp(s, "bridge") == 0)
        return LSB_SRC_BRIDGE;
    if (strcmp(s, "app") == 0)
        return LSB_SRC_APP;
    if (strcmp(s, "remote") == 0)
        return LSB_SRC_REMOTE;
    return LSB_SRC_NONE;
}

static uint32_t random_id(void)
{
    return RANDOM_ID_MIN + esp_random() % (RANDOM_ID_MAX - RANDOM_ID_MIN + 1);
}

static uint32_t id_mask(lsb_codec_t c)
{
    const lsb_codec_info_t *ci = lsb_codec_info(c);
    return ci ? ci->id_mask : 0xFFFFFFFF;
}

static bool can_send(lsb_codec_t c)
{
    const lsb_codec_info_t *ci = c < LSB_CODEC_COUNT ? lsb_codec_info(c) : NULL;
    return ci && ci->encodable;
}

static slot_t *find_slot(const char *uid)
{
    for (int i = 0; i < s_n; i++)
        if (strcmp(s_lamps[i].l.uid, uid) == 0)
            return &s_lamps[i];
    return NULL;
}

// Zhi Mei v2 and Zhi Guang 2 send the same bytes under different AD
// types, and a phone may send either under either, so they count as one.
static lsb_codec_t same_bytes(lsb_codec_t c)
{
    return c == LSB_CODEC_ZHIMEI_V2 ? LSB_CODEC_ZHIGUANG2_V2 : c;
}

static bool sender_is(const lsb_sender_t *a, lsb_codec_t codec, uint32_t id, uint8_t index)
{
    uint32_t m = id_mask(a->codec);
    return same_bytes(a->codec) == same_bytes(codec) && (a->id & m) == (id & m) && a->index == index;
}

static bool slot_matches(const slot_t *s, const lsb_sender_t *snd)
{
    if (sender_is(snd, s->l.codec, s->l.id, s->l.index))
        return true;
    for (int i = 0; i < s->l.n_follow; i++)
        if (sender_is(snd, s->l.follow[i].codec, s->l.follow[i].id, s->l.follow[i].index))
            return true;
    return false;
}

static uint16_t clamp_ct(const lsb_lamp_t *l, int k)
{
    if (k < l->ct_min_k)
        k = l->ct_min_k;
    if (k > l->ct_max_k)
        k = l->ct_max_k;
    return (uint16_t)k;
}

static float ct_fraction(const lsb_lamp_t *l, uint16_t k)
{
    if (l->ct_max_k <= l->ct_min_k)
        return 0.5f;
    return (float)(k - l->ct_min_k) / (float)(l->ct_max_k - l->ct_min_k);
}

static uint16_t ct_from_fraction(const lsb_lamp_t *l, float f)
{
    if (f < 0)
        f = 0;
    if (f > 1)
        f = 1;
    return (uint16_t)lroundf(l->ct_min_k + f * (float)(l->ct_max_k - l->ct_min_k));
}

static uint8_t pct(float f)
{
    long v = lroundf(f * 100.0f);
    return (uint8_t)(v < 1 ? 1 : v > 100 ? 100 : v);
}

static bool supports(lsb_codec_t c, lsb_op_t op)
{
    lsb_light_t lt = {.op = op, .value = 0.5f, .cold = 0.5f, .warm = 0.5f};
    lsb_cmd_t   cmd;
    return lsb_codec_from_light(c, &lt, &cmd);
}

// LampSmart Pro has no brightness or colour temperature command: its app
// sends both as cold and warm levels.
static bool levels_only(lsb_codec_t c)
{
    return !supports(c, LSB_OP_BRIGHTNESS) && supports(c, LSB_OP_COLD_WARM);
}

bool lsb_lamp_can(lsb_codec_t c, lsb_op_t op)
{
    if ((op == LSB_OP_BRIGHTNESS || op == LSB_OP_CT) && levels_only(c))
        return true;
    return supports(c, op);
}

// ha-ble-adv's cold and warm levels for a brightness and colour temperature
// (CTLightEntity.get_attrs): both channels full at the middle of the range,
// one fading out towards either end.
static void levels_of(const lsb_lamp_t *l, uint8_t brightness, uint16_t ct_k, float *cold, float *warm)
{
    float br = brightness / 100.0f;
    float f = ct_fraction(l, ct_k);  // 0 warmest, 1 coldest
    *cold = fminf(1.0f, f * 2.0f) * br;
    *warm = fminf(1.0f, (1.0f - f) * 2.0f) * br;
}

static void state_changed(slot_t *s, lsb_source_t src)
{
    s->l.state.source = src;
    s->l.state.set_ms = now_ms();
    s_state_dirty = true;
    s_state_save_at = now_ms() + STATE_SAVE_DELAY_MS;
}

// Lowercase ASCII letters and digits, anything else as one '_'.
static void slugify(const char *name, char *out, size_t len)
{
    size_t n = 0;
    bool   gap = false;
    for (const unsigned char *p = (const unsigned char *)name; *p && n + 1 < len; p++) {
        if (isalnum(*p) && *p < 0x80) {
            if (gap && n > 0 && n + 2 < len)
                out[n++] = '_';
            out[n++] = (char)tolower(*p);
            gap = false;
        } else {
            gap = true;
        }
    }
    out[n] = '\0';
}

static bool topic_taken(const char *topic, const slot_t *except)
{
    for (int i = 0; i < s_n; i++)
        if (&s_lamps[i] != except && strcmp(s_lamps[i].l.topic, topic) == 0)
            return true;
    return false;
}

// The topic part from the name, or the uid for a name without ASCII
// letters, made unique with _2, _3, ...
static void pick_topic(slot_t *s)
{
    char base[LSB_TOPIC_MAX - 3];
    slugify(s->l.name, base, sizeof(base));
    if (base[0] == '\0')
        strlcpy(base, s->l.uid, sizeof(base));
    strlcpy(s->l.topic, base, sizeof(s->l.topic));
    for (int i = 2; topic_taken(s->l.topic, s) && i < 100; i++)
        snprintf(s->l.topic, sizeof(s->l.topic), "%s_%d", base, i);
}

// ---------------------------------------------------------------- settings

static void sender_to_json(cJSON *arr, const lsb_sender_t *f)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "codec", lsb_codec_info(f->codec)->name);
    cJSON_AddNumberToObject(o, "id", f->id);
    cJSON_AddNumberToObject(o, "index", f->index);
    cJSON_AddItemToArray(arr, o);
}

static esp_err_t save_lamp(const slot_t *s)
{
    cJSON *doc = lsb_settings_load_obj(s->l.uid);
    if (doc == NULL)
        return ESP_FAIL;  // stored but unreadable: leave it alone
    lsb_json_set_str(doc, "name", s->l.name);
    lsb_json_set_str(doc, "codec", lsb_codec_info(s->l.codec)->name);
    lsb_json_set_num(doc, "id", s->l.id);
    lsb_json_set_num(doc, "index", s->l.index);
    lsb_json_set_num(doc, "seed", s->seed);
    lsb_json_set_num(doc, "ct_min", s->l.ct_min_k);
    lsb_json_set_num(doc, "ct_max", s->l.ct_max_k);
    lsb_json_set_num(doc, "tx_ms", s->l.tx_ms);
    lsb_json_set_str(doc, "topic", s->l.topic);
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < s->l.n_follow; i++)
        sender_to_json(arr, &s->l.follow[i]);
    lsb_json_set_item(doc, "follow", arr);
    esp_err_t err = lsb_settings_save(s->l.uid, doc);
    cJSON_Delete(doc);
    return err;
}

static bool parse_sender(const cJSON *o, lsb_sender_t *out)
{
    lsb_codec_t c = lsb_codec_from_name(lsb_json_str(o, "codec", ""));
    double      id = lsb_json_num(o, "id", -1);
    double      index = lsb_json_num(o, "index", -1);
    if (c >= LSB_CODEC_COUNT || id < 0 || id > 0xFFFFFFFF || index < 0 || index > 255)
        return false;
    out->codec = c;
    out->id = (uint32_t)id;
    out->index = (uint8_t)index;
    return true;
}

static bool uid_valid(const char *key)
{
    if (key[0] != 'l' || key[1] == '\0')
        return false;
    for (const char *p = key + 1; *p; p++)
        if (!isdigit((unsigned char)*p))
            return false;
    return strlen(key) < LSB_UID_LEN;
}

static void load_lamp(const char *key, void *ctx)
{
    if (!uid_valid(key) || s_n >= LSB_LAMP_MAX)
        return;
    cJSON *doc = lsb_settings_load(key);
    if (doc == NULL)
        return;
    lsb_codec_t c = lsb_codec_from_name(lsb_json_str(doc, "codec", ""));
    if (!can_send(c)) {
        ESP_LOGW(TAG, "Lamp %s has an unknown codec, skipped", key);
        cJSON_Delete(doc);
        return;
    }
    slot_t *s = &s_lamps[s_n];
    memset(s, 0, sizeof(*s));
    strlcpy(s->l.uid, key, sizeof(s->l.uid));
    strlcpy(s->l.name, lsb_json_str(doc, "name", key), sizeof(s->l.name));
    s->l.codec = c;
    s->l.id = (uint32_t)lsb_json_num(doc, "id", 0);
    s->l.index = (uint8_t)lsb_json_num(doc, "index", 1);
    s->seed = (uint8_t)lsb_json_num(doc, "seed", 0);
    s->l.ct_min_k = (uint16_t)lsb_json_num(doc, "ct_min", DEFAULT_CT_MIN_K);
    s->l.ct_max_k = (uint16_t)lsb_json_num(doc, "ct_max", DEFAULT_CT_MAX_K);
    s->l.tx_ms = (uint16_t)lsb_json_num(doc, "tx_ms", LSB_TX_DEFAULT_MS);
    strlcpy(s->l.topic, lsb_json_str(doc, "topic", ""), sizeof(s->l.topic));
    const cJSON *arr = cJSON_GetObjectItem(doc, "follow");
    const cJSON *it;
    cJSON_ArrayForEach(it, arr)
    {
        if (s->l.n_follow < LSB_FOLLOW_MAX && parse_sender(it, &s->l.follow[s->l.n_follow]))
            s->l.n_follow++;
    }
    s->tx_count = (uint8_t)esp_random();
    s->l.state.brightness = 100;
    s->l.state.ct_k = (uint16_t)((s->l.ct_min_k + s->l.ct_max_k) / 2);
    cJSON_Delete(doc);
    s_n++;
}

static int uid_number(const char *uid)
{
    return atoi(uid + 1);
}

static int cmp_slots(const void *a, const void *b)
{
    return uid_number(((const slot_t *)a)->l.uid) - uid_number(((const slot_t *)b)->l.uid);
}

static void load_states(void)
{
    cJSON *doc = lsb_settings_load("lstate");
    if (doc == NULL)
        return;
    for (int i = 0; i < s_n; i++) {
        slot_t      *s = &s_lamps[i];
        const cJSON *o = cJSON_GetObjectItem(doc, s->l.uid);
        if (!cJSON_IsObject(o))
            continue;
        s->l.state.on = lsb_json_bool(o, "on", false);
        s->l.state.brightness = pct((float)lsb_json_num(o, "bri", 100) / 100.0f);
        s->l.state.ct_k = clamp_ct(&s->l, (int)lsb_json_num(o, "ct", s->l.state.ct_k));
        s->l.state.night = lsb_json_bool(o, "night", false);
        s->l.state.source = source_from_name(lsb_json_str(o, "src", NULL));
        s->l.state.set_ms = 0;  // before this start: age unknown
    }
    cJSON_Delete(doc);
}

static void save_states(void)
{
    cJSON *doc = cJSON_CreateObject();
    lock();
    for (int i = 0; i < s_n; i++) {
        const lsb_lamp_state_t *st = &s_lamps[i].l.state;
        if (st->source == LSB_SRC_NONE)
            continue;
        cJSON *o = cJSON_AddObjectToObject(doc, s_lamps[i].l.uid);
        cJSON_AddBoolToObject(o, "on", st->on);
        cJSON_AddNumberToObject(o, "bri", st->brightness);
        cJSON_AddNumberToObject(o, "ct", st->ct_k);
        cJSON_AddBoolToObject(o, "night", st->night);
        cJSON_AddStringToObject(o, "src", lsb_source_name(st->source));
    }
    s_state_dirty = false;
    unlock();
    lsb_settings_save("lstate", doc);
    cJSON_Delete(doc);
}

static int next_uid_number(void)
{
    cJSON *doc = lsb_settings_load_obj("lamps");
    if (doc == NULL)
        return -1;
    int next = (int)lsb_json_num(doc, "next", 1);
    for (int i = 0; i < s_n; i++)  // never below a lamp that exists
        if (uid_number(s_lamps[i].l.uid) >= next)
            next = uid_number(s_lamps[i].l.uid) + 1;
    lsb_json_set_num(doc, "next", next + 1);
    esp_err_t err = lsb_settings_save("lamps", doc);
    cJSON_Delete(doc);
    return err == ESP_OK ? next : -1;
}

// ---------------------------------------------------------------- sending

// seed: the lamp's, for codecs that keep one; ignored for those that pick
// theirs as their app does.
static bool send(lsb_codec_t codec, uint32_t id, uint8_t index, uint8_t *tx, uint16_t seed, const lsb_light_t *lt,
                 uint16_t air_ms)
{
    lsb_cmd_t cmd;
    if (!lsb_codec_from_light(codec, lt, &cmd))
        return false;
    lsb_conf_t conf = {.id = id, .index = index, .tx_count = *tx};
    if (!lsb_codec_info(codec)->app_seed)
        conf.seed = seed;
    lsb_codec_next_tx(codec, &conf);
    *tx = conf.tx_count;
    uint8_t adv[LSB_ADV_MAX];
    size_t  n = lsb_codec_encode(codec, &cmd, &conf, adv);
    if (n == 0)
        return false;
    return lsb_ble_send(adv, n, air_ms, lsb_codec_info(codec)->interval_ms) == ESP_OK;
}

// Sends one command for the lamp `uid`, outside the lock, and holds the
// lamp for its codec's hold time (`extra_hold_ms` more).
static void send_for_lamp(const char *uid, const lsb_light_t *lt, int extra_hold_ms)
{
    lock();
    slot_t *s = find_slot(uid);
    if (s == NULL) {
        unlock();
        return;
    }
    lsb_codec_t codec = s->l.codec;
    uint32_t    id = s->l.id;
    uint8_t     index = s->l.index, tx = s->tx_count, seed = s->seed;
    uint16_t    air = s->l.tx_ms;
    unlock();

    bool ok = send(codec, id, index, &tx, seed, lt, air);

    lock();
    s = find_slot(uid);
    if (s) {
        s->tx_count = tx;
        s->hold_until_ms = now_ms() + lsb_codec_info(codec)->gap_ms + extra_hold_ms;
    }
    unlock();
    if (!ok)
        ESP_LOGW(TAG, "%s: a command wasn't sent", uid);
}

// One step of pairing; false when there is nothing to do now.
static bool pairing_step(int64_t *wait_ms)
{
    lock();
    if (s_pair.p.phase == LSB_PAIRING_SENDING && now_ms() >= s_pair.end_ms) {
        s_pair.p.phase = LSB_PAIRING_SENT;
        ESP_LOGI(TAG, "Pairing: sent %u rounds", (unsigned)s_pair.p.rounds);
    }
    if (s_pair.p.phase == LSB_PAIRING_SENDING) {
        lsb_codec_t c = s_pair.p.codecs[s_pair.next];
        uint32_t    id = s_pair.p.id;
        uint8_t     index = s_pair.p.index, tx = s_pair.tx[c];
        if (++s_pair.next >= s_pair.p.n_codecs) {
            s_pair.next = 0;
            s_pair.p.rounds++;
        }
        unlock();
        lsb_light_t lt = {.op = LSB_OP_PAIR};
        send(c, id, index, &tx, 0, &lt, PAIR_AIR_MS);
        lock();
        s_pair.tx[c] = tx;
        unlock();
        vTaskDelay(pdMS_TO_TICKS(PAIR_GAP_MS));
        return true;
    }
    if (s_pair.test_codec >= 0) {
        lsb_codec_t c = (lsb_codec_t)s_pair.test_codec;
        if (s_pair.test_stage == 2 && now_ms() < s_pair.test_on_at) {
            int64_t w = s_pair.test_on_at - now_ms();
            if (w < *wait_ms)
                *wait_ms = w;
            unlock();
            return false;
        }
        int         stage = s_pair.test_stage;
        uint32_t    id = s_pair.p.id;
        uint8_t     index = s_pair.p.index, tx = s_pair.tx[c];
        lsb_light_t lt = {.op = stage == 1 ? LSB_OP_OFF : LSB_OP_ON};
        if (stage == 1) {
            s_pair.test_stage = 2;
            s_pair.test_on_at = now_ms() + BLINK_OFF_MS;
        } else {
            s_pair.test_codec = -1;
        }
        unlock();
        send(c, id, index, &tx, 0, &lt, TEST_AIR_MS);
        lock();
        s_pair.tx[c] = tx;
        unlock();
        return true;
    }
    unlock();
    return false;
}

static bool special_step(void)
{
    special_item_t it;
    if (xQueueReceive(s_special, &it, 0) != pdTRUE)
        return false;
    lsb_light_t lt = {0};
    switch (it.op) {
    case SP_PAIR:
        lt.op = LSB_OP_PAIR;
        send_for_lamp(it.uid, &lt, 0);
        break;
    case SP_UNPAIR:
        lt.op = LSB_OP_UNPAIR;
        send_for_lamp(it.uid, &lt, 0);
        break;
    case SP_BLINK:
        lt.op = LSB_OP_OFF;
        // The "on" half goes as a pending power change after the pause.
        send_for_lamp(it.uid, &lt, BLINK_OFF_MS);
        lock();
        slot_t *s = find_slot(it.uid);
        if (s) {
            s->p_power = true;
            s->p_on = true;
        }
        unlock();
        break;
    }
    return true;
}

// Sends the next waiting light change of the next lamp that has one and
// isn't being held. Lowers *wait_ms to when a held lamp is free.
static bool lights_step(int64_t *wait_ms)
{
    lock();
    int64_t t = now_ms();
    for (int k = 0; k < s_n; k++) {
        int     i = (s_rr + k) % s_n;
        slot_t *s = &s_lamps[i];
        if (!(s->p_power || s->p_bri || s->p_ct || s->p_night))
            continue;
        if (t < s->hold_until_ms) {
            if (s->hold_until_ms - t < *wait_ms)
                *wait_ms = s->hold_until_ms - t;
            continue;
        }
        lsb_light_t lt = {0};
        if (s->p_power) {
            s->p_power = false;
            lt.op = s->p_on ? LSB_OP_ON : LSB_OP_OFF;
        } else if (s->p_night) {
            s->p_night = false;
            lt.op = LSB_OP_NIGHT;
        } else if (levels_only(s->l.codec)) {
            // One command for both, from the assumed state.
            s->p_bri = s->p_ct = false;
            lt.op = LSB_OP_COLD_WARM;
            levels_of(&s->l, s->l.state.brightness, s->l.state.ct_k, &lt.cold, &lt.warm);
        } else if (s->p_bri) {
            s->p_bri = false;
            lt.op = LSB_OP_BRIGHTNESS;
            lt.value = s->bri / 100.0f;
        } else {
            s->p_ct = false;
            lt.op = LSB_OP_CT;
            lt.value = ct_fraction(&s->l, s->ct);
        }
        char uid[LSB_UID_LEN];
        strlcpy(uid, s->l.uid, sizeof(uid));
        s_rr = (i + 1) % s_n;
        unlock();
        send_for_lamp(uid, &lt, 0);
        return true;
    }
    unlock();
    return false;
}

static void listen_check(int64_t *wait_ms)
{
    bool ended = false;
    lock();
    if (s_listen.on) {
        int64_t left = s_listen.end_ms - now_ms();
        if (left <= 0) {
            s_listen.on = false;
            ended = true;
        } else if (left < *wait_ms) {
            *wait_ms = left;
        }
    }
    unlock();
    if (ended) {
        lsb_ble_set_listen(false);
        ESP_LOGI(TAG, "Listening ended");
    }
}

static void lamp_task(void *arg)
{
    for (;;) {
        int64_t wait = 60000;
        bool    did = pairing_step(&wait) || special_step() || lights_step(&wait);
        listen_check(&wait);
        if (s_state_dirty) {
            int64_t left = s_state_save_at - now_ms();
            if (left <= 0)
                save_states();
            else if (left < wait)
                wait = left;
        }
        if (!did)
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait > 0 ? wait : 1));
    }
}

// ---------------------------------------------------------------- hearing

static bool seen_recently(const uint8_t *data, uint8_t len)
{
    int64_t t = now_ms();
    for (int i = 0; i < RECENT_SLOTS; i++) {
        if (s_recent[i].len == len && t - s_recent[i].ms < REPEAT_WINDOW_MS &&
            memcmp(s_recent[i].data, data, len) == 0) {
            s_recent[i].ms = t;
            return true;
        }
    }
    s_recent[s_recent_next].len = len;
    memcpy(s_recent[s_recent_next].data, data, len);
    s_recent[s_recent_next].ms = t;
    s_recent_next = (s_recent_next + 1) % RECENT_SLOTS;
    return false;
}

static void heard_note(const lsb_sender_t *snd, lsb_op_t op, uint8_t cmd, int8_t rssi, bool fresh)
{
    lsb_heard_t *h = NULL;
    for (int i = 0; i < s_listen.n_heard; i++)
        if (sender_is(&s_listen.heard[i].sender, snd->codec, snd->id, snd->index))
            h = &s_listen.heard[i];
    if (h == NULL) {
        if (!fresh)
            return;
        if (s_listen.n_heard < LSB_HEARD_MAX) {
            h = &s_listen.heard[s_listen.n_heard++];
        } else {  // replace the one heard longest ago
            h = &s_listen.heard[0];
            for (int i = 1; i < LSB_HEARD_MAX; i++)
                if (s_listen.heard[i].last_ms < h->last_ms)
                    h = &s_listen.heard[i];
        }
        memset(h, 0, sizeof(*h));
        h->sender = *snd;
        h->rssi = rssi;
    }
    if (fresh) {
        h->count++;
        h->last_op = op;
        h->cmd = cmd;
    }
    if (rssi > h->rssi || fresh)
        h->rssi = rssi;
    h->last_ms = now_ms();
}

static void raw_note(const lsb_ble_adv_t *a)
{
    lsb_raw_t *r = NULL;
    for (int i = 0; i < s_listen.n_raw; i++) {
        lsb_raw_t *x = &s_listen.raw[i];
        if (x->len == a->len && memcmp(x->addr, a->addr, 6) == 0 && memcmp(x->data, a->data, a->len) == 0) {
            r = x;
            break;
        }
    }
    if (r == NULL) {
        if (s_listen.n_raw < LSB_RAW_MAX) {
            r = &s_listen.raw[s_listen.n_raw++];
        } else {  // keep the loudest
            r = &s_listen.raw[0];
            for (int i = 1; i < LSB_RAW_MAX; i++)
                if (s_listen.raw[i].rssi < r->rssi)
                    r = &s_listen.raw[i];
            if (a->rssi <= r->rssi)
                return;
        }
        memset(r, 0, sizeof(*r));
        memcpy(r->addr, a->addr, 6);
        r->addr_type = a->addr_type;
        r->len = a->len;
        memcpy(r->data, a->data, a->len);
        r->rssi = a->rssi;
    }
    r->count++;
    if (a->rssi > r->rssi)
        r->rssi = a->rssi;
    r->last_ms = now_ms();
}

// A heard light command, applied to the lamp's assumed state.
static void apply(slot_t *s, const lsb_light_t *lt, lsb_source_t src)
{
    lsb_lamp_state_t *st = &s->l.state;
    switch (lt->op) {
    case LSB_OP_ON:
        st->on = true;
        st->night = false;
        break;
    case LSB_OP_OFF:
        st->on = false;
        st->night = false;
        break;
    case LSB_OP_BRIGHTNESS:
        st->on = true;
        st->night = false;
        st->brightness = pct(lt->value);
        break;
    case LSB_OP_CT:
        st->on = true;
        st->night = false;
        st->ct_k = ct_from_fraction(&s->l, lt->value);
        break;
    case LSB_OP_COLD_WARM: {
        // levels_of, reversed (CTLightEntity.apply_attrs).
        float hi = lt->cold > lt->warm ? lt->cold : lt->warm;
        st->on = hi > 0;
        st->night = false;
        if (hi > 0) {
            st->brightness = pct(hi);
            float f = lt->cold < lt->warm ? lt->cold / lt->warm / 2.0f : 1.0f - lt->warm / lt->cold / 2.0f;
            st->ct_k = ct_from_fraction(&s->l, f);
        }
        break;
    }
    case LSB_OP_NIGHT:
        st->on = true;
        st->night = true;
        break;
    default:
        return;  // pairing and the rest leave the state alone
    }
    state_changed(s, src);
}

static void on_adv(const lsb_ble_adv_t *a, void *ctx)
{
    lsb_codec_t c;
    lsb_cmd_t   cmd;
    lsb_conf_t  conf;
    if (!lsb_codec_decode(a->data, a->len, &c, &cmd, &conf)) {
        if (s_listen.on && a->rssi >= LSB_RAW_MIN_RSSI) {
            lock();
            raw_note(a);
            unlock();
        }
        return;
    }
    lsb_sender_t snd = {.codec = c, .id = conf.id & id_mask(c), .index = conf.index};
    lsb_light_t  lt = {.op = LSB_OP_NONE};
    bool         light = lsb_codec_to_light(c, &cmd, &lt);

    lock();
    bool fresh = !seen_recently(a->data, a->len);
    if (s_listen.on)
        heard_note(&snd, light ? lt.op : LSB_OP_NONE, cmd.cmd, a->rssi, fresh);
    if (!fresh) {
        unlock();
        return;
    }
    s_stats.heard++;
    char uid[LSB_UID_LEN] = "";
    for (int i = 0; i < s_n && light; i++) {
        if (slot_matches(&s_lamps[i], &snd)) {
            apply(&s_lamps[i], &lt, c == LSB_CODEC_ZHIJIA_REMOTE ? LSB_SRC_REMOTE : LSB_SRC_APP);
            strlcpy(uid, s_lamps[i].l.uid, sizeof(uid));
            s_stats.matched++;
            break;
        }
    }
    unlock();
    ESP_LOGI(TAG, "Heard %s %06lX/%u cmd %02X%s%s", lsb_codec_info(c)->name, (unsigned long)snd.id, snd.index,
             cmd.cmd, uid[0] ? " for " : "", uid);
    if (uid[0])
        notify(uid);
}

// ---------------------------------------------------------------- the API

esp_err_t lsb_lamp_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_special = xQueueCreate(8, sizeof(special_item_t));
    if (s_mx == NULL || s_special == NULL)
        return ESP_ERR_NO_MEM;
    lsb_settings_foreach("l", load_lamp, NULL);
    qsort(s_lamps, s_n, sizeof(slot_t), cmp_slots);
    for (int i = 0; i < s_n; i++)
        if (s_lamps[i].l.topic[0] == '\0' || topic_taken(s_lamps[i].l.topic, &s_lamps[i]))
            pick_topic(&s_lamps[i]);
    load_states();
    ESP_LOGI(TAG, "%d lamp%s", s_n, s_n == 1 ? "" : "s");
    if (xTaskCreate(lamp_task, "lamp", 6144, NULL, 5, &s_task) != pdPASS)
        return ESP_ERR_NO_MEM;
    return lsb_ble_start(on_adv, NULL);
}

void lsb_lamp_add_listener(lsb_lamp_listener_t cb, void *ctx)
{
    for (int i = 0; i < LISTENERS; i++) {
        if (s_listeners[i].cb == NULL) {
            s_listeners[i].ctx = ctx;
            s_listeners[i].cb = cb;
            return;
        }
    }
}

int lsb_lamp_count(void)
{
    return s_n;
}

bool lsb_lamp_get(int i, lsb_lamp_t *out)
{
    lock();
    bool ok = i >= 0 && i < s_n;
    if (ok)
        *out = s_lamps[i].l;
    unlock();
    return ok;
}

bool lsb_lamp_find(const char *uid, lsb_lamp_t *out)
{
    lock();
    slot_t *s = find_slot(uid);
    if (s && out)
        *out = s->l;
    unlock();
    return s != NULL;
}

bool lsb_lamp_find_topic(const char *topic, lsb_lamp_t *out)
{
    bool ok = false;
    lock();
    for (int i = 0; i < s_n && !ok; i++) {
        if (strcmp(s_lamps[i].l.topic, topic) == 0) {
            *out = s_lamps[i].l;
            ok = true;
        }
    }
    unlock();
    return ok;
}

bool lsb_lamp_find_sender(const lsb_sender_t *snd, char uid[LSB_UID_LEN])
{
    bool ok = false;
    lock();
    for (int i = 0; i < s_n && !ok; i++) {
        if (slot_matches(&s_lamps[i], snd)) {
            strlcpy(uid, s_lamps[i].l.uid, LSB_UID_LEN);
            ok = true;
        }
    }
    unlock();
    return ok;
}

static void set_name(slot_t *s, const char *name)
{
    // Cut at a character boundary, not inside a UTF-8 sequence.
    size_t n = strlen(name);
    if (n > LSB_NAME_MAX) {
        n = LSB_NAME_MAX;
        while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80)
            n--;
    }
    memcpy(s->l.name, name, n);
    s->l.name[n] = '\0';
}

esp_err_t lsb_lamp_add(const char *name, lsb_codec_t codec, uint32_t id, uint8_t index, lsb_lamp_t *out)
{
    if (!can_send(codec) || name == NULL)
        return ESP_ERR_INVALID_ARG;
    lock();
    if (s_n >= LSB_LAMP_MAX) {
        unlock();
        return ESP_ERR_NO_MEM;
    }
    int num = next_uid_number();
    if (num < 0) {
        unlock();
        return ESP_FAIL;
    }
    slot_t *s = &s_lamps[s_n];
    memset(s, 0, sizeof(*s));
    snprintf(s->l.uid, sizeof(s->l.uid), "l%d", num);
    set_name(s, name[0] ? name : s->l.uid);
    s->l.codec = codec;
    s->l.id = id ? id : random_id();
    s->l.index = index;
    s->seed = (uint8_t)(1 + esp_random() % 0xF5);
    s->l.ct_min_k = DEFAULT_CT_MIN_K;
    s->l.ct_max_k = DEFAULT_CT_MAX_K;
    s->l.tx_ms = LSB_TX_DEFAULT_MS;
    s->tx_count = (uint8_t)esp_random();
    s->l.state.brightness = 100;
    s->l.state.ct_k = (DEFAULT_CT_MIN_K + DEFAULT_CT_MAX_K) / 2;
    s_n++;
    pick_topic(s);
    esp_err_t err = save_lamp(s);
    if (err != ESP_OK) {
        s_n--;
        unlock();
        return err;
    }
    if (out)
        *out = s->l;
    ESP_LOGI(TAG, "Added %s \"%s\": %s, ID %06lX, index %u", s->l.uid, s->l.name, lsb_codec_info(codec)->name,
             (unsigned long)s->l.id, s->l.index);
    unlock();
    notify(NULL);
    return ESP_OK;
}

esp_err_t lsb_lamp_update(const char *uid, const lsb_lamp_edit_t *e, lsb_lamp_t *out)
{
    if ((e->set_codec && !can_send(e->codec)) || e->index > 255 ||
        (e->tx_ms && (e->tx_ms < LSB_TX_MIN_MS || e->tx_ms > LSB_TX_MAX_MS)) ||
        (e->set_follow && e->n_follow > LSB_FOLLOW_MAX))
        return ESP_ERR_INVALID_ARG;
    lock();
    slot_t *s = find_slot(uid);
    if (s == NULL) {
        unlock();
        return ESP_ERR_NOT_FOUND;
    }
    int ct_min = e->ct_min_k ? e->ct_min_k : s->l.ct_min_k;
    int ct_max = e->ct_max_k ? e->ct_max_k : s->l.ct_max_k;
    if (ct_min < LSB_CT_MIN_K || ct_max > LSB_CT_MAX_K || ct_min >= ct_max) {
        unlock();
        return ESP_ERR_INVALID_ARG;
    }
    slot_t before = *s;
    bool   renamed = false;
    if (e->name && e->name[0] && strcmp(e->name, s->l.name) != 0) {
        set_name(s, e->name);
        renamed = true;
    }
    if (e->set_codec)
        s->l.codec = e->codec;
    if (e->set_id)
        s->l.id = e->id;
    if (e->index >= 0)
        s->l.index = (uint8_t)e->index;
    s->l.ct_min_k = (uint16_t)ct_min;
    s->l.ct_max_k = (uint16_t)ct_max;
    s->l.state.ct_k = clamp_ct(&s->l, s->l.state.ct_k);
    if (e->tx_ms)
        s->l.tx_ms = (uint16_t)e->tx_ms;
    if (e->set_follow) {
        s->l.n_follow = e->n_follow;
        memcpy(s->l.follow, e->follow, sizeof(lsb_sender_t) * e->n_follow);
    }
    if (renamed)
        pick_topic(s);
    esp_err_t err = save_lamp(s);
    if (err != ESP_OK)
        *s = before;
    else if (out)
        *out = s->l;
    unlock();
    if (err == ESP_OK)
        notify(renamed ? NULL : uid);
    return err;
}

esp_err_t lsb_lamp_follow(const char *uid, const lsb_sender_t *snd, lsb_lamp_t *out)
{
    if (snd->codec >= LSB_CODEC_COUNT)
        return ESP_ERR_INVALID_ARG;
    lock();
    slot_t *s = find_slot(uid);
    if (s == NULL) {
        unlock();
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = ESP_OK;
    if (!slot_matches(s, snd)) {
        if (s->l.n_follow >= LSB_FOLLOW_MAX) {
            err = ESP_ERR_NO_MEM;
        } else {
            s->l.follow[s->l.n_follow++] = *snd;
            err = save_lamp(s);
            if (err != ESP_OK)
                s->l.n_follow--;
        }
    }
    if (err == ESP_OK && out)
        *out = s->l;
    unlock();
    if (err == ESP_OK)
        notify(uid);
    return err;
}

esp_err_t lsb_lamp_remove(const char *uid)
{
    lock();
    slot_t *s = find_slot(uid);
    if (s == NULL) {
        unlock();
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = lsb_settings_erase(uid);
    if (err == ESP_OK || err == ESP_ERR_NOT_FOUND) {
        int i = (int)(s - s_lamps);
        memmove(&s_lamps[i], &s_lamps[i + 1], sizeof(slot_t) * (s_n - i - 1));
        s_n--;
        s_state_dirty = true;
        s_state_save_at = now_ms();
        err = ESP_OK;
        ESP_LOGI(TAG, "Removed %s", uid);
    }
    unlock();
    if (err == ESP_OK) {
        notify(NULL);
        wake();
    }
    return err;
}

esp_err_t lsb_lamp_command(const char *uid, const lsb_lamp_cmd_t *cmd, lsb_lamp_t *out)
{
    if (cmd->on < -1 || cmd->on > 2 || cmd->brightness < 0 || cmd->brightness > 100 || cmd->ct_k < 0)
        return ESP_ERR_INVALID_ARG;
    lock();
    slot_t *s = find_slot(uid);
    if (s == NULL) {
        unlock();
        return ESP_ERR_NOT_FOUND;
    }
    lsb_codec_t c = s->l.codec;
    if ((cmd->on >= 0 && !(supports(c, LSB_OP_ON) && supports(c, LSB_OP_OFF))) ||
        (cmd->brightness && !lsb_lamp_can(c, LSB_OP_BRIGHTNESS)) || (cmd->ct_k && !lsb_lamp_can(c, LSB_OP_CT)) ||
        (cmd->night && !supports(c, LSB_OP_NIGHT))) {
        unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    lsb_lamp_state_t *st = &s->l.state;
    int               on = cmd->on == 2 ? !st->on : cmd->on;
    if (on == 0) {
        s->p_power = true;
        s->p_on = false;
        s->p_bri = s->p_ct = s->p_night = false;
        st->on = false;
        st->night = false;
    } else {
        // A brightness, colour or night change for a lamp that is (or may
        // be) off goes after an "on".
        if (on == 1 || !st->on) {
            s->p_power = true;
            s->p_on = true;
            st->on = true;
        }
        if (cmd->night) {
            s->p_night = true;
            s->p_bri = s->p_ct = false;
            st->night = true;
        }
        if (cmd->brightness) {
            s->p_bri = true;
            s->bri = (uint8_t)cmd->brightness;
            s->p_night = false;
            st->brightness = s->bri;
            st->night = false;
        }
        if (cmd->ct_k) {
            s->p_ct = true;
            s->ct = clamp_ct(&s->l, cmd->ct_k);
            s->p_night = false;
            st->ct_k = s->ct;
            st->night = false;
        }
    }
    state_changed(s, LSB_SRC_BRIDGE);
    if (out)
        *out = s->l;
    unlock();
    wake();
    notify(uid);
    return ESP_OK;
}

// ---------------------------------------------------------------- scenes

// Bright sits mid-range, where a LampSmart Pro lamp lights both channels
// fully: its brightest. Either end lights one channel only.
static const lsb_lamp_scene_t SCENES[] = {
    {"bright", "Bright", 100, 50},
    {"reading", "Reading", 100, 80},
    {"daylight", "Daylight", 100, 100},
    {"cozy", "Cozy", 50, 10},
    {"movie", "Movie", 15, 20},
};
#define N_SCENES ((int)(sizeof(SCENES) / sizeof(SCENES[0])))

int lsb_lamp_scene_count(void)
{
    return N_SCENES;
}

const lsb_lamp_scene_t *lsb_lamp_scene_get(int i)
{
    return i >= 0 && i < N_SCENES ? &SCENES[i] : NULL;
}

int lsb_lamp_scene_find(const char *s)
{
    if (s == NULL)
        return -1;
    for (int i = 0; i < N_SCENES; i++)
        if (!strcasecmp(s, SCENES[i].id) || !strcasecmp(s, SCENES[i].name))
            return i;
    char *end;
    long  n = strtol(s, &end, 10);
    return end != s && *end == '\0' && n >= 1 && n <= N_SCENES ? (int)n - 1 : -1;
}

// Rounded to the page's 50 K slider steps.
int lsb_lamp_scene_ct_k(const lsb_lamp_t *l, int i)
{
    if (i < 0 || i >= N_SCENES)
        return 0;
    int span = l->ct_max_k - l->ct_min_k;
    int k = l->ct_min_k + (span * SCENES[i].ct_pct + 50) / 100;
    return clamp_ct(l, (k + 25) / 50 * 50);
}

int lsb_lamp_scene_of(const lsb_lamp_t *l)
{
    const lsb_lamp_state_t *st = &l->state;
    bool bri = lsb_lamp_can(l->codec, LSB_OP_BRIGHTNESS), ct = lsb_lamp_can(l->codec, LSB_OP_CT);
    if (!st->on || st->night || !(bri || ct))
        return -1;
    for (int i = 0; i < N_SCENES; i++)
        if ((!bri || st->brightness == SCENES[i].brightness) && (!ct || st->ct_k == lsb_lamp_scene_ct_k(l, i)))
            return i;
    return -1;
}

esp_err_t lsb_lamp_scene(const char *uid, int i, lsb_lamp_t *out)
{
    if (i < 0 || i >= N_SCENES)
        return ESP_ERR_INVALID_ARG;
    // "On" as well: the assumed state may be wrong (the wall switch, an app
    // out of range), and a scene should light the lamp whatever it was.
    lsb_lamp_cmd_t c = {.on = 1};
    lock();
    slot_t *s = find_slot(uid);
    if (s == NULL) {
        unlock();
        return ESP_ERR_NOT_FOUND;
    }
    if (lsb_lamp_can(s->l.codec, LSB_OP_BRIGHTNESS))
        c.brightness = SCENES[i].brightness;
    if (lsb_lamp_can(s->l.codec, LSB_OP_CT))
        c.ct_k = lsb_lamp_scene_ct_k(&s->l, i);
    unlock();
    if (!c.brightness && !c.ct_k)
        return ESP_ERR_NOT_SUPPORTED;
    return lsb_lamp_command(uid, &c, out);
}

static esp_err_t queue_special(const char *uid, special_t op)
{
    if (!lsb_lamp_find(uid, NULL))
        return ESP_ERR_NOT_FOUND;
    special_item_t it = {.op = (uint8_t)op};
    strlcpy(it.uid, uid, sizeof(it.uid));
    if (xQueueSend(s_special, &it, 0) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    wake();
    return ESP_OK;
}

esp_err_t lsb_lamp_pair(const char *uid)
{
    ESP_LOGI(TAG, "%s: pairing", uid);
    return queue_special(uid, SP_PAIR);
}

esp_err_t lsb_lamp_unpair(const char *uid)
{
    ESP_LOGI(TAG, "%s: unpairing", uid);
    return queue_special(uid, SP_UNPAIR);
}

esp_err_t lsb_lamp_blink(const char *uid)
{
    esp_err_t err = queue_special(uid, SP_BLINK);
    if (err == ESP_OK) {
        lock();
        slot_t *s = find_slot(uid);
        if (s) {
            s->l.state.on = true;  // where the blink ends
            s->l.state.night = false;
            state_changed(s, LSB_SRC_BRIDGE);
        }
        unlock();
        notify(uid);
    }
    return err;
}

// ---------------------------------------------------------------- pairing

const char *lsb_pairing_phase_name(lsb_pairing_phase_t p)
{
    switch (p) {
    case LSB_PAIRING_SENDING: return "sending";
    case LSB_PAIRING_SENT: return "sent";
    default: return "idle";
    }
}

static void pairing_copy(lsb_pairing_t *out)
{
    *out = s_pair.p;
    out->remaining_s = 0;
    if (s_pair.p.phase == LSB_PAIRING_SENDING) {
        int64_t left = s_pair.end_ms - now_ms();
        out->remaining_s = left > 0 ? (int)((left + 999) / 1000) : 0;
    }
}

esp_err_t lsb_pairing_start(const char *family, lsb_pairing_t *out)
{
    lsb_codec_t codecs[LSB_CODEC_COUNT];
    size_t      n = 0;
    if (strcmp(family, "all") == 0) {
        for (int c = 0; c < LSB_CODEC_COUNT; c++)
            if (can_send((lsb_codec_t)c))
                codecs[n++] = (lsb_codec_t)c;
    } else {
        size_t got = lsb_codec_family(family, codecs, LSB_CODEC_COUNT);
        for (size_t i = 0; i < got; i++)
            if (can_send(codecs[i]))
                codecs[n++] = codecs[i];
    }
    if (n == 0 || strlen(family) >= sizeof(s_pair.p.family))
        return ESP_ERR_INVALID_ARG;
    lock();
    if (s_pair.p.phase == LSB_PAIRING_SENDING) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_pair.p, 0, sizeof(s_pair.p));
    s_pair.p.phase = LSB_PAIRING_SENDING;
    strlcpy(s_pair.p.family, family, sizeof(s_pair.p.family));
    // One ID that every codec of the pairing carries whole.
    uint32_t mask = 0xFFFFFFFF;
    for (size_t i = 0; i < n; i++)
        mask &= id_mask(codecs[i]);
    do
        s_pair.p.id = random_id() & mask;
    while (s_pair.p.id < RANDOM_ID_MIN);
    s_pair.p.index = 1;
    s_pair.p.n_codecs = (uint8_t)n;
    memcpy(s_pair.p.codecs, codecs, sizeof(lsb_codec_t) * n);
    for (int c = 0; c < LSB_CODEC_COUNT; c++)
        s_pair.tx[c] = (uint8_t)esp_random();
    s_pair.next = 0;
    s_pair.test_codec = -1;
    s_pair.end_ms = now_ms() + LSB_PAIRING_SECONDS * 1000;
    if (out)
        pairing_copy(out);
    unlock();
    ESP_LOGI(TAG, "Pairing: sending Pair in %u codec%s (%s) with ID %04lX for %d s", (unsigned)n, n == 1 ? "" : "s",
             family, (unsigned long)s_pair.p.id, LSB_PAIRING_SECONDS);
    wake();
    return ESP_OK;
}

void lsb_pairing_get(lsb_pairing_t *out)
{
    lock();
    pairing_copy(out);
    unlock();
}

esp_err_t lsb_pairing_test(lsb_codec_t codec)
{
    lock();
    if (s_pair.p.phase == LSB_PAIRING_IDLE) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    bool ours = false;
    for (int i = 0; i < s_pair.p.n_codecs; i++)
        ours |= s_pair.p.codecs[i] == codec;
    if (!ours) {
        unlock();
        return ESP_ERR_INVALID_ARG;
    }
    s_pair.test_codec = codec;
    s_pair.test_stage = 1;
    unlock();
    ESP_LOGI(TAG, "Pairing: blinking with %s", lsb_codec_info(codec)->name);
    wake();
    return ESP_OK;
}

esp_err_t lsb_pairing_finish(lsb_codec_t codec, const char *name, lsb_lamp_t *out)
{
    lock();
    bool     ok = s_pair.p.phase != LSB_PAIRING_IDLE;
    bool     ours = false;
    uint32_t id = s_pair.p.id;
    uint8_t  index = s_pair.p.index;
    for (int i = 0; i < s_pair.p.n_codecs; i++)
        ours |= s_pair.p.codecs[i] == codec;
    unlock();
    if (!ok)
        return ESP_ERR_INVALID_STATE;
    if (!ours)
        return ESP_ERR_INVALID_ARG;
    esp_err_t err = lsb_lamp_add(name, codec, id, index, out);
    if (err == ESP_OK)
        lsb_pairing_cancel();
    return err;
}

void lsb_pairing_cancel(void)
{
    lock();
    s_pair.p.phase = LSB_PAIRING_IDLE;
    s_pair.test_codec = -1;
    unlock();
}

// ---------------------------------------------------------------- listening

esp_err_t lsb_listen_start(int seconds)
{
    if (seconds < 10 || seconds > 300)
        return ESP_ERR_INVALID_ARG;
    lock();
    memset(&s_listen, 0, sizeof(s_listen));
    s_listen.on = true;
    s_listen.end_ms = now_ms() + (int64_t)seconds * 1000;
    unlock();
    lsb_ble_set_listen(true);
    ESP_LOGI(TAG, "Listening for %d s", seconds);
    wake();
    return ESP_OK;
}

void lsb_listen_stop(void)
{
    lock();
    bool was = s_listen.on;
    s_listen.on = false;
    unlock();
    if (was) {
        lsb_ble_set_listen(false);
        ESP_LOGI(TAG, "Listening stopped");
    }
}

bool lsb_listen_running(int *remaining_s)
{
    lock();
    int64_t left = s_listen.on ? s_listen.end_ms - now_ms() : 0;
    bool    on = s_listen.on && left > 0;
    unlock();
    if (remaining_s)
        *remaining_s = on ? (int)((left + 999) / 1000) : 0;
    return on;
}

static int cmp_heard(const void *a, const void *b)
{
    int64_t x = ((const lsb_heard_t *)a)->last_ms, y = ((const lsb_heard_t *)b)->last_ms;
    return x < y ? 1 : x > y ? -1 : 0;
}

int lsb_listen_heard(lsb_heard_t *out, int max)
{
    lock();
    int n = s_listen.n_heard < max ? s_listen.n_heard : max;
    lsb_heard_t all[LSB_HEARD_MAX];
    memcpy(all, s_listen.heard, sizeof(lsb_heard_t) * s_listen.n_heard);
    int total = s_listen.n_heard;
    unlock();
    qsort(all, total, sizeof(lsb_heard_t), cmp_heard);
    memcpy(out, all, sizeof(lsb_heard_t) * n);
    return n;
}

static int cmp_raw(const void *a, const void *b)
{
    return ((const lsb_raw_t *)b)->rssi - ((const lsb_raw_t *)a)->rssi;
}

int lsb_listen_raw(lsb_raw_t *out, int max)
{
    lock();
    int total = s_listen.n_raw;
    if (total > LSB_RAW_MAX)
        total = LSB_RAW_MAX;
    lsb_raw_t *all = malloc(sizeof(lsb_raw_t) * (total ? total : 1));
    if (all)
        memcpy(all, s_listen.raw, sizeof(lsb_raw_t) * total);
    unlock();
    if (all == NULL)
        return 0;
    qsort(all, total, sizeof(lsb_raw_t), cmp_raw);  // loudest first
    int n = total < max ? total : max;
    memcpy(out, all, sizeof(lsb_raw_t) * n);
    free(all);
    return n;
}

void lsb_lamp_stats(lsb_lamp_stats_t *out)
{
    lock();
    *out = s_stats;
    unlock();
}
