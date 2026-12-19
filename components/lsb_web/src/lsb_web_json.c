// SPDX-License-Identifier: GPL-3.0-or-later
//
// The JSON shapes of docs/http-api.md.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lsb_ble.h"
#include "lsb_homekit.h"
#include "lsb_mqtt.h"
#include "lsb_net.h"
#include "lsb_ota.h"
#include "lsb_settings.h"
#include "lsb_web_priv.h"

static void add_str_or_null(cJSON *o, const char *name, const char *v)
{
    if (v && v[0]) {
        cJSON_AddStringToObject(o, name, v);
    } else {
        cJSON_AddNullToObject(o, name);
    }
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

cJSON *json_info(const web_ctx_t *ctx)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "product", "LampSmartBridge32");
    cJSON_AddStringToObject(o, "version", lsb_ota_version());
    cJSON_AddStringToObject(o, "bridge_id", lsb_net_bridge_id());
    char host[48];
    lsb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(o, "hostname", host);
    cJSON_AddStringToObject(o, "mode", ctx->setup ? "setup" : "normal");
    cJSON_AddStringToObject(o, "admin", auth_admin_name(auth_admin()));
    cJSON_AddBoolToObject(o, "session", ctx->session);
    cJSON_AddStringToObject(o, "via", ctx->hotspot ? "hotspot" : "home");
    char lang[LSB_LANG_MAX + 1] = "";
    lsb_settings_get_str("ui", "lang", lang, sizeof(lang));
    add_str_or_null(o, "lang", lang);

    // App families in the order pairing offers them, each with its codecs.
    cJSON *families = cJSON_AddArrayToObject(o, "families");
    const char *seen[LSB_CODEC_COUNT];
    int n_seen = 0;
    for (int c = 0; c < LSB_CODEC_COUNT; c++) {
        const lsb_codec_info_t *ci = lsb_codec_info((lsb_codec_t)c);
        if (!ci->encodable) {
            continue;
        }
        bool known = false;
        for (int i = 0; i < n_seen; i++) {
            known |= strcmp(seen[i], ci->family) == 0;
        }
        if (known) {
            continue;
        }
        seen[n_seen++] = ci->family;
        cJSON *f = cJSON_CreateObject();
        cJSON_AddStringToObject(f, "id", ci->family);
        cJSON *codecs = cJSON_AddArrayToObject(f, "codecs");
        lsb_codec_t list[LSB_CODEC_COUNT];
        size_t n = lsb_codec_family(ci->family, list, LSB_CODEC_COUNT);
        for (size_t i = 0; i < n; i++) {
            if (lsb_codec_info(list[i])->encodable) {
                cJSON_AddItemToArray(codecs, cJSON_CreateString(lsb_codec_info(list[i])->name));
            }
        }
        cJSON_AddItemToArray(families, f);
    }
    cJSON *codecs = cJSON_AddArrayToObject(o, "codecs");
    for (int c = 0; c < LSB_CODEC_COUNT; c++) {
        const lsb_codec_info_t *ci = lsb_codec_info((lsb_codec_t)c);
        if (ci->encodable) {
            cJSON_AddItemToArray(codecs, cJSON_CreateString(ci->name));
        }
    }
    cJSON *scenes = cJSON_AddArrayToObject(o, "scenes");
    for (int i = 0; i < lsb_lamp_scene_count(); i++) {
        const lsb_lamp_scene_t *sc = lsb_lamp_scene_get(i);
        cJSON *s = cJSON_CreateObject();
        cJSON_AddStringToObject(s, "id", sc->id);
        cJSON_AddStringToObject(s, "name", sc->name);
        cJSON_AddNumberToObject(s, "brightness", sc->brightness);
        cJSON_AddNumberToObject(s, "ct_pct", sc->ct_pct);
        cJSON_AddItemToArray(scenes, s);
    }
    return o;
}

cJSON *json_sender(const lsb_sender_t *s)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "codec", lsb_codec_info(s->codec)->name);
    cJSON_AddNumberToObject(o, "id", s->id);
    cJSON_AddNumberToObject(o, "index", s->index);
    return o;
}

cJSON *json_lamp(const lsb_lamp_t *l)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "uid", l->uid);
    cJSON_AddStringToObject(o, "name", l->name);
    cJSON_AddStringToObject(o, "codec", lsb_codec_info(l->codec)->name);
    cJSON_AddNumberToObject(o, "id", l->id);
    cJSON_AddNumberToObject(o, "index", l->index);
    cJSON_AddNumberToObject(o, "ct_min_k", l->ct_min_k);
    cJSON_AddNumberToObject(o, "ct_max_k", l->ct_max_k);
    cJSON_AddNumberToObject(o, "tx_ms", l->tx_ms);
    cJSON_AddStringToObject(o, "topic", l->topic);
    cJSON *follow = cJSON_AddArrayToObject(o, "follow");
    for (int i = 0; i < l->n_follow; i++) {
        cJSON_AddItemToArray(follow, json_sender(&l->follow[i]));
    }
    cJSON *st = cJSON_AddObjectToObject(o, "state");
    cJSON_AddBoolToObject(st, "on", l->state.on);
    cJSON_AddNumberToObject(st, "brightness", l->state.brightness);
    cJSON_AddNumberToObject(st, "ct_k", l->state.ct_k);
    cJSON_AddBoolToObject(st, "night", l->state.night);
    int scene = lsb_lamp_scene_of(l);
    add_str_or_null(st, "scene", scene >= 0 ? lsb_lamp_scene_get(scene)->id : NULL);
    add_str_or_null(st, "source", lsb_source_name(l->state.source));
    if (l->state.source != LSB_SRC_NONE && l->state.set_ms > 0) {
        cJSON_AddNumberToObject(st, "age_s", (double)((now_ms() - l->state.set_ms) / 1000));
    } else {
        cJSON_AddNullToObject(st, "age_s");
    }
    return o;
}

bool json_parse_id(const cJSON *item, uint32_t *out)
{
    if (cJSON_IsNumber(item)) {
        if (item->valuedouble < 0 || item->valuedouble > 0xFFFFFFFF) {
            return false;
        }
        *out = (uint32_t)item->valuedouble;
        return true;
    }
    if (cJSON_IsString(item)) {
        const char *s = item->valuestring;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            s += 2;
        }
        if (!s[0] || strlen(s) > 8) {
            return false;
        }
        char *end;
        unsigned long v = strtoul(s, &end, 16);
        if (*end) {
            return false;
        }
        *out = (uint32_t)v;
        return true;
    }
    return false;
}

static const char *reset_reason(void)
{
    return lsb_sys_restart_reason();
}

cJSON *json_bridge_info(void)
{
    cJSON *o = cJSON_CreateObject();
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(o, "version", app->version);
    cJSON_AddStringToObject(o, "idf", esp_get_idf_version());
    char built[40];
    snprintf(built, sizeof(built), "%s %s", app->date, app->time);
    cJSON_AddStringToObject(o, "build_time", built);
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    cJSON_AddStringToObject(o, "chip", lsb_ota_chip_name());
    cJSON_AddNumberToObject(o, "cores", chip.cores);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    cJSON_AddNumberToObject(o, "flash_mb", flash / (1024 * 1024));
    cJSON_AddBoolToObject(o, "psram", heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0);
    cJSON_AddNumberToObject(o, "heap_free", esp_get_free_heap_size());
    cJSON_AddNumberToObject(o, "heap_min", esp_get_minimum_free_heap_size());
    cJSON_AddNumberToObject(o, "heap_largest", heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    cJSON_AddNumberToObject(o, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddStringToObject(o, "reset_reason", reset_reason());

    cJSON *wifi = lsb_net_info_json();
    uint8_t mac[6];
    lsb_net_base_mac(mac);
    char macs[18];
    snprintf(macs, sizeof(macs), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON_AddStringToObject(wifi, "mac", macs);
    cJSON_AddItemToObject(o, "wifi", wifi);

    cJSON_AddItemToObject(o, "mqtt", lsb_mqtt_info_json());

    lsb_homekit_status_t hs;
    lsb_homekit_status(&hs, false);
    cJSON *hk = cJSON_AddObjectToObject(o, "homekit");
    cJSON_AddBoolToObject(hk, "enabled", hs.enabled);
    cJSON_AddBoolToObject(hk, "running", hs.running);
    cJSON_AddBoolToObject(hk, "paired", hs.controllers > 0);
    cJSON_AddNumberToObject(hk, "controllers", hs.controllers);
    if (hs.error) {
        cJSON_AddStringToObject(hk, "error", hs.error);
    } else {
        cJSON_AddNullToObject(hk, "error");
    }

    lsb_ble_stats_t bs;
    lsb_ble_stats(&bs);
    lsb_lamp_stats_t ls;
    lsb_lamp_stats(&ls);
    cJSON *ble = cJSON_AddObjectToObject(o, "ble");
    cJSON_AddBoolToObject(ble, "ready", lsb_ble_ready());
    cJSON_AddNumberToObject(ble, "sent", bs.sent);
    cJSON_AddNumberToObject(ble, "send_errors", bs.errors);
    cJSON_AddNumberToObject(ble, "heard", bs.heard);
    cJSON_AddNumberToObject(ble, "decoded", ls.heard);
    cJSON_AddNumberToObject(ble, "matched", ls.matched);
    cJSON_AddNumberToObject(o, "lamps", lsb_lamp_count());
    return o;
}
