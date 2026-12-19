// SPDX-License-Identifier: GPL-3.0-or-later
//
// MQTT with Tasmota's topic layout (docs/mqtt.md). The bridge has a device
// topic, <topic> (lampsmart_<bridge ID> unless set), and each lamp is a
// level below it: <dt> is <topic>/<lamp topic>.
//
//   cmnd/<dt>/<Command>   Power, Dimmer, CT, Night, State, Pair, Unpair,
//                         Blink. An empty payload asks for the value.
//   stat/<dt>/RESULT      {"<Command>": value} or {"Command": "Error", ...}
//   tele/<dt>/STATE       the assumed state, after every change and every
//                         telemetry interval
//   tele/<topic>/LWT      Online / Offline: the bridge (MQTT last will)
//   tele/<topic>/STATE    the bridge's own telemetry
//
// The lamps never report anything, so a lamp has no LWT of its own: its
// state is what the bridge last sent, or heard the app or a remote send.
//
// Home Assistant discovery (optional) publishes a light entity per lamp.

#include "lsb_mqtt.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lsb_lamp.h"
#include "lsb_mqtt_rules.h"
#include "lsb_net.h"
#include "lsb_settings.h"
#include "mqtt_client.h"

static const char *TAG = "mqtt";

#define DT_MAX (MQR_TOPIC_MAX + 1 + LSB_TOPIC_MAX)

typedef struct {
    bool enabled;
    char host[64];
    int port;
    char user[64];
    char pass[64];
    char topic[MQR_TOPIC_MAX + 1];
    int tele_s;
    bool ha;
} cfg_t;

typedef enum {
    Q_LAMP,       // a lamp's state or settings changed
    Q_LAMPS,      // lamps were added, removed or renamed
    Q_RECONFIG,   // settings changed
    Q_CONNECTED,
} q_type_t;

typedef struct {
    uint8_t type;
    char uid[LSB_UID_LEN];
} q_item_t;

// What the current session published for a lamp, to clear it when the
// lamp goes or its topic changes.
typedef struct {
    char uid[LSB_UID_LEN];
    char dt[DT_MAX + 1];
    bool disc_sent;
} tracked_t;

static struct {
    cfg_t cfg;
    lsb_mqtt_state_t state;
    char error[20];
    esp_mqtt_client_handle_t client;
    QueueHandle_t q;
    TaskHandle_t task;
    lsb_mqtt_listener_t listener;
    void *listener_ctx;
    char bridge_dt[MQR_TOPIC_MAX + 1];
    tracked_t lamps[LSB_LAMP_MAX];
    int n_lamps;
    bool discovered;
    int64_t next_tele_ms;
    int64_t disc_ms;   // when to publish discovery in a new session; 0: done
} s;

// ---- Settings ------------------------------------------------------------------

static void load_cfg(cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    cJSON *d = lsb_settings_load("mqtt");
    c->enabled = lsb_json_bool(d, "enabled", false);
    strlcpy(c->host, lsb_json_str(d, "host", ""), sizeof(c->host));
    c->port = (int)lsb_json_num(d, "port", 1883);
    strlcpy(c->user, lsb_json_str(d, "user", ""), sizeof(c->user));
    strlcpy(c->pass, lsb_json_str(d, "pass", ""), sizeof(c->pass));
    mqr_topic(lsb_json_str(d, "topic", ""), lsb_net_bridge_id(), c->topic, sizeof(c->topic));
    c->tele_s = (int)lsb_json_num(d, "tele", 60);
    c->ha = lsb_json_bool(d, "ha", true);
    cJSON_Delete(d);
    if (c->tele_s < 10) {
        c->tele_s = 10;
    }
}

void lsb_mqtt_topic(char *out, size_t len)
{
    char topic[MQR_TOPIC_MAX + 1] = "";
    lsb_settings_get_str("mqtt", "topic", topic, sizeof(topic));
    mqr_topic(topic, lsb_net_bridge_id(), out, len);
}

const char *lsb_mqtt_state_name(lsb_mqtt_state_t st)
{
    switch (st) {
    case LSB_MQTT_CONNECTING:
        return "connecting";
    case LSB_MQTT_CONNECTED:
        return "connected";
    case LSB_MQTT_ERROR:
        return "error";
    default:
        return "off";
    }
}

lsb_mqtt_state_t lsb_mqtt_state(void)
{
    return s.state;
}

const char *lsb_mqtt_error(void)
{
    return s.error[0] ? s.error : NULL;
}

void lsb_mqtt_set_listener(lsb_mqtt_listener_t cb, void *ctx)
{
    s.listener_ctx = ctx;
    s.listener = cb;
}

static void set_state(lsb_mqtt_state_t st, const char *error)
{
    bool changed = st != s.state || strcmp(s.error, error ? error : "") != 0;
    s.state = st;
    strlcpy(s.error, error ? error : "", sizeof(s.error));
    if (changed && s.listener) {
        s.listener(s.listener_ctx);
    }
}

cJSON *lsb_mqtt_config_json(void)
{
    cfg_t c;
    load_cfg(&c);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", c.enabled);
    cJSON_AddStringToObject(o, "host", c.host);
    cJSON_AddNumberToObject(o, "port", c.port);
    cJSON_AddStringToObject(o, "user", c.user);
    cJSON *pw = cJSON_AddObjectToObject(o, "password");
    cJSON_AddBoolToObject(pw, "set", c.pass[0] != '\0');
    cJSON_AddStringToObject(o, "topic", c.topic);
    char def[MQR_TOPIC_MAX + 1];
    mqr_topic(NULL, lsb_net_bridge_id(), def, sizeof(def));
    cJSON_AddStringToObject(o, "topic_default", def);
    cJSON_AddNumberToObject(o, "telemetry_s", c.tele_s);
    cJSON_AddBoolToObject(o, "ha_discovery", c.ha);
    cJSON_AddStringToObject(o, "state", lsb_mqtt_state_name(s.state));
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    memset(&c, 0, sizeof(c));
    return o;
}

static esp_err_t start_task(void);

esp_err_t lsb_mqtt_config_put(const cJSON *b, char *err, size_t err_len)
{
    cJSON *d = lsb_settings_load_obj("mqtt");
    if (!d) {
        strlcpy(err, "storage", err_len);
        return ESP_FAIL;
    }
    const cJSON *v;
    esp_err_t res = ESP_OK;
#define FAIL(code)                         \
    do {                                   \
        strlcpy(err, code, err_len);       \
        res = ESP_ERR_INVALID_ARG;         \
        goto done;                         \
    } while (0)
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "enabled"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        lsb_json_set_bool(d, "enabled", cJSON_IsTrue(v));
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "host"))) {
        if (!cJSON_IsString(v) || strlen(v->valuestring) >= 64 || strchr(v->valuestring, '/')) {
            FAIL("bad_host");
        }
        lsb_json_set_str(d, "host", v->valuestring);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "port"))) {
        if (!cJSON_IsNumber(v) || v->valueint < 1 || v->valueint > 65535) {
            FAIL("bad_port");
        }
        lsb_json_set_num(d, "port", v->valueint);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "user"))) {
        if (!cJSON_IsString(v) || strlen(v->valuestring) >= 64) {
            FAIL("bad_request");
        }
        lsb_json_set_str(d, "user", v->valuestring);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "password"))) {
        if (cJSON_IsNull(v)) {
            lsb_json_set_str(d, "pass", "");
        } else if (cJSON_IsString(v) && strlen(v->valuestring) < 64) {
            lsb_json_set_str(d, "pass", v->valuestring);
        } else {
            FAIL("bad_request");
        }
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "topic"))) {
        // Null, empty or the default itself: follow the default, so a
        // bridge whose settings move to another keeps its own ID.
        char def[MQR_TOPIC_MAX + 1];
        mqr_topic(NULL, lsb_net_bridge_id(), def, sizeof(def));
        if (cJSON_IsNull(v) || (cJSON_IsString(v) && (!v->valuestring[0] || strcmp(v->valuestring, def) == 0))) {
            lsb_json_set_str(d, "topic", NULL);
        } else if (cJSON_IsString(v) && mqr_name_ok(v->valuestring, MQR_TOPIC_MAX)) {
            lsb_json_set_str(d, "topic", v->valuestring);
        } else {
            FAIL("bad_topic");
        }
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "telemetry_s"))) {
        if (!cJSON_IsNumber(v) || v->valueint < 10 || v->valueint > 3600) {
            FAIL("bad_request");
        }
        lsb_json_set_num(d, "tele", v->valueint);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "ha_discovery"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        lsb_json_set_bool(d, "ha", cJSON_IsTrue(v));
    }
    if (lsb_json_bool(d, "enabled", false) && !lsb_json_str(d, "host", "")[0]) {
        FAIL("bad_host");
    }
    if (lsb_settings_save("mqtt", d) != ESP_OK) {
        FAIL("storage");
    }
#undef FAIL
done:
    cJSON_Delete(d);
    if (res == ESP_OK && s.q) {
        if (s.task) {
            q_item_t it = {.type = Q_RECONFIG};
            xQueueSend(s.q, &it, pdMS_TO_TICKS(100));
        } else {
            // The task starts once MQTT is first enabled, and reads the
            // new settings itself.
            cfg_t *c = malloc(sizeof(*c));
            if (c) {
                load_cfg(c);
                if (c->enabled && start_task() != ESP_OK) {
                    res = ESP_ERR_NO_MEM;
                    strlcpy(err, "no_memory", err_len);
                }
                free(c);
            }
        }
    }
    return res;
}

cJSON *lsb_mqtt_info_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", lsb_mqtt_state_name(s.state));
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    if (s.cfg.enabled && s.cfg.host[0]) {
        cJSON_AddStringToObject(o, "client_id", s.bridge_dt);
    } else {
        cJSON_AddNullToObject(o, "client_id");
    }
    return o;
}

// ---- Publishing --------------------------------------------------------------------

static void pub(const char *topic, const char *payload, bool retain)
{
    if (s.client && s.state == LSB_MQTT_CONNECTED) {
        esp_mqtt_client_publish(s.client, topic, payload, 0, retain ? 1 : 0, retain);
    }
}

static void pub_json(const char *topic, cJSON *o, bool retain)
{
    char *t = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (t) {
        pub(topic, t, retain);
        free(t);
    }
}

static void lamp_dt(const lsb_lamp_t *l, char *out, size_t len)
{
    snprintf(out, len, "%s/%s", s.bridge_dt, l->topic);
}

static const char *on_off(bool v)
{
    return v ? "ON" : "OFF";
}

static int mireds(int kelvin)
{
    return kelvin > 0 ? (1000000 + kelvin / 2) / kelvin : 0;
}

static bool can(const lsb_lamp_t *l, lsb_op_t op)
{
    return lsb_lamp_can(l->codec, op);
}

// A lamp's assumed state, as tele/<dt>/STATE carries it.
static cJSON *state_json(const lsb_lamp_t *l)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "POWER", on_off(l->state.on));
    cJSON_AddNumberToObject(o, "Dimmer", l->state.brightness);
    cJSON_AddNumberToObject(o, "CT", mireds(l->state.ct_k));
    cJSON_AddNumberToObject(o, "Kelvin", l->state.ct_k);
    cJSON_AddStringToObject(o, "Night", on_off(l->state.night));
    int scene = lsb_lamp_scene_of(l);
    if (scene >= 0) {
        cJSON_AddStringToObject(o, "Scene", lsb_lamp_scene_get(scene)->name);
    } else {
        cJSON_AddNullToObject(o, "Scene");
    }
    const char *src = lsb_source_name(l->state.source);
    if (src) {
        cJSON_AddStringToObject(o, "Source", src);
    } else {
        cJSON_AddNullToObject(o, "Source");
    }
    return o;
}

static void publish_state(const lsb_lamp_t *l)
{
    char dt[DT_MAX + 1], topic[DT_MAX + 16];
    lamp_dt(l, dt, sizeof(dt));
    snprintf(topic, sizeof(topic), "tele/%s/STATE", dt);
    pub_json(topic, state_json(l), false);
}

static tracked_t *find_tracked(const char *uid)
{
    for (int i = 0; i < s.n_lamps; i++) {
        if (strcmp(s.lamps[i].uid, uid) == 0) {
            return &s.lamps[i];
        }
    }
    return NULL;
}

static void subscribe(void)
{
    char topic[MQR_TOPIC_MAX + 16];
    snprintf(topic, sizeof(topic), "cmnd/%s/+/+", s.bridge_dt);
    esp_mqtt_client_subscribe(s.client, topic, 0);
    snprintf(topic, sizeof(topic), "cmnd/%s/+", s.bridge_dt);
    esp_mqtt_client_subscribe(s.client, topic, 0);
}

// ---- Home Assistant discovery ----------------------------------------------------------

static void disc_topic(const char *dt, char *out, size_t len)
{
    snprintf(out, len, "homeassistant/light/%s/config", dt);
}

static void clear_discovery(const char *dt)
{
    char topic[DT_MAX + 40];
    disc_topic(dt, topic, sizeof(topic));
    pub(topic, "", true);
}

static void add_topic(cJSON *o, const char *key, const char *dir, const char *dt, const char *leaf)
{
    char buf[DT_MAX + 24];
    snprintf(buf, sizeof(buf), "%s/%s/%s", dir, dt, leaf);
    cJSON_AddStringToObject(o, key, buf);
}

static void publish_discovery(const lsb_lamp_t *l, const char *dt)
{
    char uid[48], buf[DT_MAX + 24];
    snprintf(uid, sizeof(uid), "lampsmartbridge32_%s_%s", lsb_net_bridge_id(), l->uid);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNullToObject(o, "name");  // the entity is the device
    cJSON_AddStringToObject(o, "unique_id", uid);
    cJSON *dev = cJSON_AddObjectToObject(o, "device");
    cJSON *ids = cJSON_AddArrayToObject(dev, "identifiers");
    cJSON_AddItemToArray(ids, cJSON_CreateString(uid));
    cJSON_AddStringToObject(dev, "name", l->name);
    cJSON_AddStringToObject(dev, "manufacturer", "LampSmartBridge32");
    cJSON_AddStringToObject(dev, "model", lsb_codec_info(l->codec)->name);
    snprintf(buf, sizeof(buf), "tele/%s/LWT", s.bridge_dt);
    cJSON_AddStringToObject(o, "availability_topic", buf);
    cJSON_AddStringToObject(o, "payload_available", "Online");
    cJSON_AddStringToObject(o, "payload_not_available", "Offline");
    add_topic(o, "command_topic", "cmnd", dt, "Power");
    add_topic(o, "state_topic", "tele", dt, "STATE");
    cJSON_AddStringToObject(o, "state_value_template", "{{ value_json.POWER }}");
    cJSON_AddStringToObject(o, "payload_on", "ON");
    cJSON_AddStringToObject(o, "payload_off", "OFF");
    // "on" goes first, then the brightness or colour, as the bridge sends them.
    cJSON_AddStringToObject(o, "on_command_type", "first");
    if (can(l, LSB_OP_BRIGHTNESS)) {
        add_topic(o, "brightness_command_topic", "cmnd", dt, "Dimmer");
        add_topic(o, "brightness_state_topic", "tele", dt, "STATE");
        cJSON_AddStringToObject(o, "brightness_value_template", "{{ value_json.Dimmer }}");
        cJSON_AddNumberToObject(o, "brightness_scale", 100);
    }
    if (can(l, LSB_OP_CT)) {
        add_topic(o, "color_temp_command_topic", "cmnd", dt, "CT");
        add_topic(o, "color_temp_state_topic", "tele", dt, "STATE");
        cJSON_AddStringToObject(o, "color_temp_value_template", "{{ value_json.CT }}");
        cJSON_AddNumberToObject(o, "min_mireds", mireds(l->ct_max_k));
        cJSON_AddNumberToObject(o, "max_mireds", mireds(l->ct_min_k));
    }
    // Effects: the night light and the scenes.
    bool night = can(l, LSB_OP_NIGHT), scenes = can(l, LSB_OP_BRIGHTNESS) || can(l, LSB_OP_CT);
    if (night || scenes) {
        add_topic(o, "effect_command_topic", "cmnd", dt, "Effect");
        add_topic(o, "effect_state_topic", "tele", dt, "STATE");
        cJSON_AddStringToObject(o, "effect_value_template",
                                "{{ 'Night' if value_json.Night == 'ON' else (value_json.Scene or 'None') }}");
        cJSON *fx = cJSON_AddArrayToObject(o, "effect_list");
        if (night) {
            cJSON_AddItemToArray(fx, cJSON_CreateString("Night"));
        }
        for (int i = 0; scenes && i < lsb_lamp_scene_count(); i++) {
            cJSON_AddItemToArray(fx, cJSON_CreateString(lsb_lamp_scene_get(i)->name));
        }
    }
    char topic[DT_MAX + 40];
    disc_topic(dt, topic, sizeof(topic));
    pub_json(topic, o, true);
}

// ---- Commands ----------------------------------------------------------------------

static void result(const char *dt, const char *cmd, cJSON *value, const char *error)
{
    char topic[DT_MAX + 16];
    snprintf(topic, sizeof(topic), "stat/%s/RESULT", dt);
    cJSON *o = cJSON_CreateObject();
    if (error) {
        cJSON_Delete(value);
        cJSON_AddStringToObject(o, "Command", "Error");
        cJSON_AddStringToObject(o, "Error", error);
        cJSON_AddStringToObject(o, "Input", cmd);
    } else {
        cJSON_AddItemToObject(o, cmd, value);
    }
    pub_json(topic, o, false);
}

static int parse_on_off(const char *v)
{
    if (!strcasecmp(v, "ON") || !strcmp(v, "1") || !strcasecmp(v, "true")) {
        return 1;
    }
    if (!strcasecmp(v, "OFF") || !strcmp(v, "0") || !strcasecmp(v, "false")) {
        return 0;
    }
    if (!strcasecmp(v, "TOGGLE") || !strcmp(v, "2")) {
        return 2;
    }
    return -1;
}

static bool parse_int(const char *v, int lo, int hi, int *out)
{
    char *end;
    long n = strtol(v, &end, 10);
    if (end == v || *end || n < lo || n > hi) {
        return false;
    }
    *out = (int)n;
    return true;
}

static void handle_command(const char *dt, const char *lamp_topic, const char *cmd, const char *val)
{
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return;
    }
    if (!lsb_lamp_find_topic(lamp_topic, l)) {
        free(l);
        return;
    }
    lsb_lamp_cmd_t c = {.on = -1};
    const char *err = NULL;
    bool query = val[0] == '\0';
    bool send = false;

    if (!strcasecmp(cmd, "Power")) {
        if (!query) {
            c.on = parse_on_off(val);
            err = c.on < 0 ? "bad_value" : NULL;
            send = !err;
        }
    } else if (!strcasecmp(cmd, "Dimmer")) {
        int v;
        if (!query) {
            if (!parse_int(val, 0, 100, &v)) {
                err = "bad_value";
            } else if (v == 0) {
                c.on = 0;
            } else {
                c.brightness = v;
            }
            send = !err;
        }
    } else if (!strcasecmp(cmd, "CT")) {
        int v;
        if (!query) {
            if (!parse_int(val, 100, 1000, &v)) {
                err = "bad_value";
            } else {
                c.ct_k = mireds(v);  // mireds and kelvin convert the same way
            }
            send = !err;
        }
    } else if (!strcasecmp(cmd, "Kelvin")) {
        int v;
        if (!query) {
            err = parse_int(val, 1000, 10000, &v) ? NULL : "bad_value";
            c.ct_k = err ? 0 : v;
            send = !err;
        }
    } else if (!strcasecmp(cmd, "Scene") || (!strcasecmp(cmd, "Effect") && lsb_lamp_scene_find(val) >= 0 &&
                                             strcasecmp(val, "Night") != 0)) {
        if (!query) {
            esp_err_t e = lsb_lamp_scene(l->uid, lsb_lamp_scene_find(val), l);
            err = e == ESP_ERR_NOT_SUPPORTED ? "unsupported" : e != ESP_OK ? "bad_value" : NULL;
        }
        int scene = lsb_lamp_scene_of(l);
        if (err) {
            result(dt, cmd, NULL, err);
        } else {
            result(dt, "Scene", scene >= 0 ? cJSON_CreateString(lsb_lamp_scene_get(scene)->name) : cJSON_CreateNull(),
                   NULL);
        }
        free(l);
        return;
    } else if (!strcasecmp(cmd, "Night") || !strcasecmp(cmd, "Effect")) {
        if (!query) {
            // Night ON / Effect Night: night light. Night OFF or any other
            // effect: back to the normal light.
            bool on = !strcasecmp(cmd, "Night") ? parse_on_off(val) == 1 : !strcasecmp(val, "Night");
            if (on) {
                c.night = true;
            } else {
                c.on = 1;
            }
            send = true;
        }
    } else if (!strcasecmp(cmd, "State")) {
        query = true;
    } else if (!strcasecmp(cmd, "Pair") || !strcasecmp(cmd, "Unpair") || !strcasecmp(cmd, "Blink")) {
        esp_err_t e = !strcasecmp(cmd, "Pair")     ? lsb_lamp_pair(l->uid)
                      : !strcasecmp(cmd, "Unpair") ? lsb_lamp_unpair(l->uid)
                                                   : lsb_lamp_blink(l->uid);
        result(dt, cmd, cJSON_CreateString(e == ESP_OK ? "Done" : "Busy"), e == ESP_OK ? NULL : "busy");
        free(l);
        return;
    } else {
        result(dt, cmd, NULL, "unknown_command");
        free(l);
        return;
    }

    if (send) {
        esp_err_t e = lsb_lamp_command(l->uid, &c, l);
        err = e == ESP_ERR_NOT_SUPPORTED ? "unsupported" : e != ESP_OK ? "bad_value" : NULL;
    }
    if (err) {
        result(dt, cmd, NULL, err);
    } else if (!strcasecmp(cmd, "Power")) {
        result(dt, "POWER", cJSON_CreateString(on_off(l->state.on)), NULL);
    } else if (!strcasecmp(cmd, "Dimmer")) {
        result(dt, "Dimmer", cJSON_CreateNumber(l->state.brightness), NULL);
    } else if (!strcasecmp(cmd, "CT")) {
        result(dt, "CT", cJSON_CreateNumber(mireds(l->state.ct_k)), NULL);
    } else if (!strcasecmp(cmd, "Kelvin")) {
        result(dt, "Kelvin", cJSON_CreateNumber(l->state.ct_k), NULL);
    } else if (!strcasecmp(cmd, "Night") || !strcasecmp(cmd, "Effect")) {
        result(dt, "Night", cJSON_CreateString(on_off(l->state.night)), NULL);
    } else {
        // State: the whole assumed state, as the answer and as telemetry.
        char topic[DT_MAX + 16];
        snprintf(topic, sizeof(topic), "stat/%s/RESULT", dt);
        pub_json(topic, state_json(l), false);
        publish_state(l);
    }
    free(l);
}

// cmnd/<topic>/State (or Status): every lamp's assumed state in one answer,
// keyed by lamp topic, with the bridge's own telemetry.
static void handle_device_command(const char *cmd)
{
    if (strcasecmp(cmd, "State") != 0 && strcasecmp(cmd, "Status") != 0) {
        result(s.bridge_dt, cmd, NULL, "unknown_command");
        return;
    }
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "UptimeSec", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "Heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(o, "RSSI", lsb_net_rssi());
    cJSON *lamps = cJSON_AddObjectToObject(o, "Lamps");
    for (int i = 0; lsb_lamp_get(i, l); i++) {
        cJSON *st = state_json(l);
        cJSON_AddStringToObject(st, "Name", l->name);
        cJSON_AddItemToObject(lamps, l->topic, st);
    }
    free(l);
    char topic[MQR_TOPIC_MAX + 16];
    snprintf(topic, sizeof(topic), "stat/%s/RESULT", s.bridge_dt);
    pub_json(topic, o, false);
}

// Tasmota's Backlog: "Power ON; Dimmer 40; CT 370", one command after
// another. The bridge merges a brightness and a colour temperature that
// wait for the same lamp, so they go out as one change.
static void handle_backlog(const char *dt, const char *lamp_topic, char *list)
{
    char *save = NULL;
    for (char *item = strtok_r(list, ";", &save); item; item = strtok_r(NULL, ";", &save)) {
        while (*item == ' ') {
            item++;
        }
        char *end = item + strlen(item);
        while (end > item && end[-1] == ' ') {
            *--end = '\0';
        }
        if (*item == '\0') {
            continue;
        }
        char *val = strchr(item, ' ');
        if (val) {
            *val++ = '\0';
            while (*val == ' ') {
                val++;
            }
        } else {
            val = end;  // the empty string: a query
        }
        if (strcasecmp(item, "Backlog") != 0) {
            handle_command(dt, lamp_topic, item, val);
        }
    }
}

// ---- The client -------------------------------------------------------------------------

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        ESP_LOGI(TAG, "Connected to %s:%d", s.cfg.host, s.cfg.port);
        set_state(LSB_MQTT_CONNECTED, NULL);
        char topic[MQR_TOPIC_MAX + 16];
        snprintf(topic, sizeof(topic), "tele/%s/LWT", s.bridge_dt);
        esp_mqtt_client_publish(s.client, topic, "Online", 0, 1, 1);
        q_item_t it = {.type = Q_CONNECTED};
        xQueueSend(s.q, &it, 0);
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        if (s.state == LSB_MQTT_CONNECTED) {
            ESP_LOGW(TAG, "Disconnected");
        }
        if (s.state != LSB_MQTT_ERROR) {
            set_state(LSB_MQTT_CONNECTING, NULL);
        }
        break;
    case MQTT_EVENT_ERROR: {
        const char *code = "unreachable";
        if (ev->error_handle) {
            if (ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
                code = ev->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME ||
                               ev->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED
                           ? "auth"
                           : "refused";
            } else if (ev->error_handle->esp_tls_last_esp_err == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) {
                code = "dns";
            }
        }
        if (strcmp(s.error, code) != 0) {
            ESP_LOGW(TAG, "Connection to %s:%d failed: %s", s.cfg.host, s.cfg.port, code);
        }
        set_state(LSB_MQTT_ERROR, code);
        break;
    }
    case MQTT_EVENT_DATA: {
        // cmnd/<topic>/<lamp topic>/<Command>
        if (ev->topic_len < 6 || ev->topic_len > 120 || ev->data_len > 160 || ev->current_data_offset) {
            break;
        }
        char topic[128], val[168], lamp[LSB_TOPIC_MAX + 1], dt[DT_MAX + 1];
        const char *cmd;
        memcpy(topic, ev->topic, ev->topic_len);
        topic[ev->topic_len] = '\0';
        memcpy(val, ev->data, ev->data_len);
        val[ev->data_len] = '\0';
        if (mqr_split_dev_cmnd(topic, s.bridge_dt, &cmd)) {
            handle_device_command(cmd);
            break;
        }
        if (!mqr_split_cmnd(topic, s.bridge_dt, lamp, sizeof(lamp), &cmd)) {
            break;
        }
        snprintf(dt, sizeof(dt), "%s/%s", s.bridge_dt, lamp);
        if (!strcasecmp(cmd, "Backlog")) {
            handle_backlog(dt, lamp, val);
        } else {
            handle_command(dt, lamp, cmd, val);
        }
        break;
    }
    default:
        break;
    }
}

static void stop_client(void)
{
    if (s.client) {
        char topic[MQR_TOPIC_MAX + 16];
        snprintf(topic, sizeof(topic), "tele/%s/LWT", s.bridge_dt);
        if (s.state == LSB_MQTT_CONNECTED) {
            if (s.bridge_dt[0]) {
                esp_mqtt_client_publish(s.client, topic, "Offline", 0, 1, 1);
            }
            // Wait, up to 3 s, for the broker to acknowledge what was sent.
            // Closing with its replies unread resets the connection: what
            // is still unsent is lost and the broker fires the last will.
            for (int i = 0; i < 60 && esp_mqtt_client_get_outbox_size(s.client) > 0; i++) {
                vTaskDelay(pdMS_TO_TICKS(50));
            }
        }
        esp_mqtt_client_stop(s.client);
        esp_mqtt_client_destroy(s.client);
        s.client = NULL;
    }
    s.n_lamps = 0;
    s.disc_ms = 0;
    s.discovered = false;
    set_state(LSB_MQTT_OFF, NULL);
}

static void start_client(void)
{
    load_cfg(&s.cfg);
    strlcpy(s.bridge_dt, s.cfg.topic, sizeof(s.bridge_dt));
    if (!s.cfg.enabled || !s.cfg.host[0]) {
        return;
    }
    char lwt[MQR_TOPIC_MAX + 16];
    snprintf(lwt, sizeof(lwt), "tele/%s/LWT", s.bridge_dt);
    esp_mqtt_client_config_t cfg = {
        .broker.address.hostname = s.cfg.host,
        .broker.address.port = (uint32_t)s.cfg.port,
        .broker.address.transport = MQTT_TRANSPORT_OVER_TCP,
        .credentials.client_id = s.bridge_dt,
        .credentials.username = s.cfg.user[0] ? s.cfg.user : NULL,
        .credentials.authentication.password = s.cfg.pass[0] ? s.cfg.pass : NULL,
        .session.last_will.topic = lwt,
        .session.last_will.msg = "Offline",
        .session.last_will.qos = 1,
        .session.last_will.retain = true,
        .session.keepalive = 60,
        .network.reconnect_timeout_ms = 10000,
        .buffer.size = 1536,
        .buffer.out_size = 1536,
        .task.stack_size = 5120,
    };
    s.client = esp_mqtt_client_init(&cfg);
    if (!s.client) {
        set_state(LSB_MQTT_ERROR, "no_memory");
        return;
    }
    esp_mqtt_client_register_event(s.client, MQTT_EVENT_ANY, on_event, NULL);
    set_state(LSB_MQTT_CONNECTING, NULL);
    ESP_LOGI(TAG, "Connecting to %s:%d", s.cfg.host, s.cfg.port);
    esp_mqtt_client_start(s.client);
}

// ---- The task ---------------------------------------------------------------------------

// Publish one lamp: discovery when due and its state. A lamp whose topic
// changed loses its old discovery config first.
static void sync_lamp(const lsb_lamp_t *l, bool force_disc)
{
    char dt[DT_MAX + 1];
    lamp_dt(l, dt, sizeof(dt));
    tracked_t *t = find_tracked(l->uid);
    if (t && strcmp(t->dt, dt) != 0) {
        if (t->disc_sent) {
            clear_discovery(t->dt);
        }
        strlcpy(t->dt, dt, sizeof(t->dt));
        t->disc_sent = false;
    }
    if (!t && s.n_lamps < LSB_LAMP_MAX) {
        t = &s.lamps[s.n_lamps++];
        strlcpy(t->uid, l->uid, sizeof(t->uid));
        strlcpy(t->dt, dt, sizeof(t->dt));
        t->disc_sent = false;
    }
    if (s.cfg.ha && s.discovered && t && (force_disc || !t->disc_sent)) {
        publish_discovery(l, dt);
        t->disc_sent = true;
    }
    publish_state(l);
}

static void sync_all(bool force_disc)
{
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return;
    }
    // Lamps that went away: clear their discovery configs.
    for (int i = 0; i < s.n_lamps;) {
        if (!lsb_lamp_find(s.lamps[i].uid, NULL)) {
            if (s.lamps[i].disc_sent) {
                clear_discovery(s.lamps[i].dt);
            }
            s.lamps[i] = s.lamps[--s.n_lamps];
        } else {
            i++;
        }
    }
    for (int i = 0; lsb_lamp_get(i, l); i++) {
        sync_lamp(l, force_disc);
    }
    free(l);
}

static void publish_bridge_tele(void)
{
    char topic[MQR_TOPIC_MAX + 16];
    snprintf(topic, sizeof(topic), "tele/%s/STATE", s.bridge_dt);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "UptimeSec", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "Heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(o, "RSSI", lsb_net_rssi());
    cJSON_AddNumberToObject(o, "Lamps", lsb_lamp_count());
    pub_json(topic, o, false);
}

// The retained topics under the old name, when the device topic changes
// while connected. Changed while disconnected, they stay on the broker.
static void clear_renamed(void)
{
    for (int i = 0; i < s.n_lamps; i++) {
        if (s.lamps[i].disc_sent) {
            clear_discovery(s.lamps[i].dt);
        }
    }
    char topic[MQR_TOPIC_MAX + 16];
    snprintf(topic, sizeof(topic), "tele/%s/LWT", s.bridge_dt);
    esp_mqtt_client_publish(s.client, topic, "", 0, 1, 1);
    s.bridge_dt[0] = '\0';  // no "Offline" under the old name
}

static void mqtt_task(void *arg)
{
    (void)arg;
    start_client();
    while (true) {
        q_item_t it;
        int64_t now = esp_timer_get_time() / 1000;
        int64_t wait = s.next_tele_ms > now ? s.next_tele_ms - now : 1000;
        if (s.disc_ms && s.disc_ms - now < wait) {
            wait = s.disc_ms > now ? s.disc_ms - now : 0;
        }
        if (xQueueReceive(s.q, &it, pdMS_TO_TICKS(wait > 60000 ? 60000 : wait)) == pdTRUE) {
            switch (it.type) {
            case Q_RECONFIG: {
                char next[MQR_TOPIC_MAX + 1];
                lsb_mqtt_topic(next, sizeof(next));
                if (s.state == LSB_MQTT_CONNECTED && strcmp(next, s.bridge_dt) != 0) {
                    clear_renamed();
                }
                stop_client();
                start_client();
                break;
            }
            case Q_CONNECTED:
                // A new session starts without subscriptions; discovery
                // follows a moment later, once Home Assistant has seen the
                // bridge come online.
                for (int i = 0; i < s.n_lamps; i++) {
                    s.lamps[i].disc_sent = false;
                }
                subscribe();
                s.discovered = false;
                sync_all(false);
                s.disc_ms = esp_timer_get_time() / 1000 + 2000;
                s.next_tele_ms = esp_timer_get_time() / 1000 + (int64_t)s.cfg.tele_s * 1000;
                break;
            case Q_LAMPS:
                if (s.state == LSB_MQTT_CONNECTED) {
                    sync_all(false);
                }
                break;
            case Q_LAMP:
                if (s.state == LSB_MQTT_CONNECTED) {
                    lsb_lamp_t *l = malloc(sizeof(*l));
                    if (l && lsb_lamp_find(it.uid, l)) {
                        // Settings may have changed (range, codec): discovery again.
                        sync_lamp(l, true);
                    }
                    free(l);
                }
                break;
            }
        }
        now = esp_timer_get_time() / 1000;
        if (s.disc_ms && now >= s.disc_ms) {
            s.disc_ms = 0;
            if (s.state == LSB_MQTT_CONNECTED) {
                s.discovered = true;
                sync_all(true);
            }
        }
        if (s.state == LSB_MQTT_CONNECTED && now >= s.next_tele_ms) {
            s.next_tele_ms = now + (int64_t)s.cfg.tele_s * 1000;
            publish_bridge_tele();
            sync_all(false);
        }
    }
}

static void on_lamp(const char *uid, void *ctx)
{
    (void)ctx;
    if (!s.q || s.state != LSB_MQTT_CONNECTED) {
        return;
    }
    q_item_t it = {.type = uid ? Q_LAMP : Q_LAMPS};
    if (uid) {
        strlcpy(it.uid, uid, sizeof(it.uid));
    }
    xQueueSend(s.q, &it, 0);
}

static esp_err_t start_task(void)
{
    if (s.task) {
        return ESP_OK;
    }
    if (xTaskCreate(mqtt_task, "lsb_mqtt", 4608, NULL, 3, &s.task) != pdPASS) {
        s.task = NULL;
        ESP_LOGE(TAG, "No memory for the MQTT task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t lsb_mqtt_start(void)
{
    if (s.q) {
        return ESP_OK;
    }
    s.q = xQueueCreate(16, sizeof(q_item_t));
    if (!s.q) {
        return ESP_ERR_NO_MEM;
    }
    lsb_lamp_add_listener(on_lamp, NULL);
    // A bridge that doesn't use MQTT has no task for it.
    cfg_t *c = malloc(sizeof(*c));
    if (!c) {
        return ESP_ERR_NO_MEM;
    }
    load_cfg(c);
    bool enabled = c->enabled;
    free(c);
    return enabled ? start_task() : ESP_OK;
}
