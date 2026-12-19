// SPDX-License-Identifier: GPL-3.0-or-later
//
// The JSON API of docs/http-api.md: access rules and every endpoint.

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lsb_homekit.h"
#include "lsb_log.h"
#include "lsb_mqtt.h"
#include "lsb_net.h"
#include "lsb_ota.h"
#include "lsb_lamp.h"
#include "lsb_settings.h"
#include "lsb_web_priv.h"
#include "sdkconfig.h"

static const char *TAG = "http";

// Who may call what (docs/http-api.md#access-rules). Setup creates the
// admin password first on the home network (the `protect` screen), so
// everything after it there runs with a session; the hotspot only does
// Wi-Fi and the handoff.
typedef enum {
    ACC_OPEN,           // always
    ACC_SESSION,        // an admin session, always
    ACC_SETUP_OPEN,     // open in setup mode (language, clock); a session afterwards
    ACC_SETUP_SESSION,  // an admin session (setup steps that also work after setup)
    ACC_SETUP_ONLY,     // setup mode only: a hotspot client or a session
    ACC_WIFI,           // hotspot clients during setup; a session, from either side, after
} access_t;

typedef esp_err_t (*handler_t)(web_ctx_t *ctx);

// ---- Helpers ------------------------------------------------------------------

static esp_err_t ok(web_ctx_t *ctx, int status)
{
    return web_json(ctx->req, status, NULL);
}

static esp_err_t bad(web_ctx_t *ctx)
{
    return web_error(ctx->req, 400, "bad_request");
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static void restart_later(const char *reason)
{
    lsb_sys_set_restart_reason(reason);
    ESP_LOGI("boot", "Restarting (%s)", reason);
    xTaskCreate(restart_task, "lsb_restart", 2048, NULL, 5, NULL);
}

static size_t utf8_chars(const char *s)
{
    size_t n = 0;
    for (; *s; s++) {
        if (((unsigned char)*s & 0xC0) != 0x80) {
            n++;
        }
    }
    return n;
}

// Copies at most len - 1 bytes of `in` without splitting a UTF-8 sequence.
static void utf8_copy(char *out, size_t len, const char *in)
{
    size_t n = strlen(in);
    if (n >= len) {
        n = len - 1;
        while (n > 0 && ((unsigned char)in[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(out, in, n);
    out[n] = '\0';
}

// ---- Common ------------------------------------------------------------------------

static esp_err_t get_info(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, json_info(ctx));
}

static esp_err_t get_reach(web_ctx_t *ctx)
{
    httpd_resp_set_hdr(ctx->req, "Access-Control-Allow-Origin", "*");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "via", ctx->hotspot ? "hotspot" : "home");
    return web_json(ctx->req, 200, o);
}

static esp_err_t get_lang(web_ctx_t *ctx)
{
    char lang[LSB_LANG_MAX + 1] = "";
    lsb_settings_get_str("ui", "lang", lang, sizeof(lang));
    cJSON *o = cJSON_CreateObject();
    if (lang[0]) {
        cJSON_AddStringToObject(o, "lang", lang);
    } else {
        cJSON_AddNullToObject(o, "lang");
    }
    return web_json(ctx->req, 200, o);
}

static esp_err_t put_lang(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(b, "lang");
    const char *lang = cJSON_IsString(l) ? l->valuestring : NULL;
    // Any well-formed code is stored: the page owns the list of languages.
    if (!b || !(cJSON_IsNull(l) || lsb_settings_lang_valid(lang))) {
        cJSON_Delete(b);
        return bad(ctx);
    }
    esp_err_t err = lsb_settings_set_str("ui", "lang", lang);
    cJSON_Delete(b);
    return err == ESP_OK ? ok(ctx, 200) : web_error(ctx->req, 500, "storage");
}

static esp_err_t put_time(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    const cJSON *tz = cJSON_GetObjectItemCaseSensitive(b, "tz_offset_min");
    const cJSON *now = cJSON_GetObjectItemCaseSensitive(b, "now");
    // The clock first: a zone's offset depends on the date.
    if (cJSON_IsNumber(now)) {
        lsb_net_set_time((int64_t)now->valuedouble);
    }
    if (cJSON_IsNumber(tz)) {
        lsb_net_browser_timezone(tz->valueint, lsb_json_str(b, "tz_name", NULL), lsb_json_str(b, "tz_rule", NULL));
    }
    cJSON_Delete(b);
    return ok(ctx, 200);
}

// ---- Wi-Fi --------------------------------------------------------------------------

static esp_err_t post_wifi_scan(web_ctx_t *ctx)
{
    return lsb_net_scan_start() == ESP_OK ? ok(ctx, 202) : web_error(ctx->req, 409, "busy");
}

static esp_err_t get_wifi_scan(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, lsb_net_scan_json());
}

static esp_err_t post_wifi_connect(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const char *ssid = lsb_json_str(b, "ssid", NULL);
    const char *pass = lsb_json_str(b, "password", "");
    esp_err_t err = !ssid ? ESP_ERR_INVALID_ARG : ctx->setup ? lsb_net_join(ssid, pass) : lsb_net_change(ssid, pass);
    if (err == ESP_OK && !ctx->setup) {
        ESP_LOGI(TAG, "Changing Wi-Fi network");
    }
    cJSON_Delete(b);
    return err == ESP_OK ? ok(ctx, 202) : bad(ctx);
}

static esp_err_t get_wifi_status(web_ctx_t *ctx)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "phase", lsb_wifi_phase_name(lsb_net_phase()));
    const char *e = lsb_wifi_error_name(lsb_net_error());
    if (e) {
        cJSON_AddStringToObject(o, "error", e);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    const char *ssid = lsb_net_join_ssid();
    if (ssid[0]) {
        cJSON_AddStringToObject(o, "ssid", ssid);
    } else {
        cJSON_AddNullToObject(o, "ssid");
    }
    char ip[16];
    if (lsb_net_sta_ip(ip, sizeof(ip))) {
        cJSON_AddStringToObject(o, "ip", ip);
    } else {
        cJSON_AddNullToObject(o, "ip");
    }
    char host[48];
    lsb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(o, "hostname", host);
    return web_json(ctx->req, 200, o);
}

// ---- Setup ---------------------------------------------------------------------------

esp_err_t web_finish_setup(const char *why)
{
    if (auth_admin() == WEB_ADMIN_UNSET) {
        return ESP_ERR_INVALID_STATE;
    }
    cJSON *doc = lsb_settings_load_obj("setup");
    if (!doc) {
        return ESP_FAIL;
    }
    lsb_json_set_bool(doc, "done", true);
    esp_err_t err = lsb_settings_save("setup", doc);
    cJSON_Delete(doc);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "Setup finished (%s)", why);
    lsb_net_setup_done();
    lsb_net_hotspot_stop_after(300);
    return ESP_OK;
}

static esp_err_t post_setup_finish(web_ctx_t *ctx)
{
    esp_err_t err = web_finish_setup("by the page");
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "no_password");
    }
    return err == ESP_OK ? ok(ctx, 200) : web_error(ctx->req, 500, "storage");
}

// ---- Admin ---------------------------------------------------------------------------

static esp_err_t post_admin_password(web_ctx_t *ctx)
{
    if (auth_admin_set()) {
        return web_error(ctx->req, 409, "password_set");
    }
    // During setup the hotspot is open to anyone in range, so the password
    // is created on the home network. After setup (a button-hold reset) it
    // may be set from either side.
    if (ctx->setup && ctx->hotspot) {
        return web_error(ctx->req, 403, "home_network_only");
    }
    cJSON *b = web_read_json(ctx->req);
    const char *pw = lsb_json_str(b, "password", NULL);
    if (!pw || utf8_chars(pw) < 8 || strlen(pw) > 128) {
        cJSON_Delete(b);
        return bad(ctx);
    }
    esp_err_t err = auth_set_password(pw);
    cJSON_Delete(b);
    if (err != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    ESP_LOGI(TAG, "Admin password set");
    auth_new_session(ctx);
    return ok(ctx, 200);
}

static esp_err_t post_admin_decline(web_ctx_t *ctx)
{
    if (auth_admin_set()) {
        return web_error(ctx->req, 409, "password_set");
    }
    // Without a password, home-network requests count as signed in; one
    // made over the hotspot would hand that to anyone in range.
    if (ctx->hotspot) {
        return web_error(ctx->req, 403, "home_network_only");
    }
    if (auth_decline() != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    ESP_LOGW(TAG, "Going without an admin password");
    auth_end_all();
    return ok(ctx, 200);
}

static esp_err_t too_many(web_ctx_t *ctx, int secs)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", "too_many_attempts");
    cJSON_AddNumberToObject(o, "retry_s", secs);
    return web_json(ctx->req, 429, o);
}

// Removing the password, from Bridge information: the bridge then goes
// without one, as if it had been declined in setup. It asks for the
// password again, as Erase All Settings does.
static esp_err_t delete_admin_password(web_ctx_t *ctx)
{
    if (!auth_admin_set()) {
        return web_error(ctx->req, 409, "no_password");
    }
    if (ctx->hotspot) {
        return web_error(ctx->req, 403, "home_network_only");
    }
    int locked = auth_locked_s(ctx->client_ip);
    if (locked) {
        return too_many(ctx, locked);
    }
    cJSON *b = web_read_json(ctx->req);
    const char *pw = lsb_json_str(b, "password", NULL);
    bool good = pw && auth_check_password(pw);
    cJSON_Delete(b);
    if (!good) {
        auth_failed(ctx->client_ip);
        ESP_LOGW(TAG, "Removing the admin password: wrong password");
        locked = auth_locked_s(ctx->client_ip);
        return locked ? too_many(ctx, locked) : web_error(ctx->req, 403, "wrong_password");
    }
    auth_succeeded(ctx->client_ip);
    if (auth_decline() != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    ESP_LOGW(TAG, "Admin password removed");
    auth_end_all();
    return ok(ctx, 200);
}

static esp_err_t post_login(web_ctx_t *ctx)
{
    int locked = auth_locked_s(ctx->client_ip);
    if (locked) {
        return too_many(ctx, locked);
    }
    cJSON *b = web_read_json(ctx->req);
    const char *pw = lsb_json_str(b, "password", NULL);
    bool good = pw && auth_check_password(pw);
    cJSON_Delete(b);
    if (!good) {
        auth_failed(ctx->client_ip);
        ESP_LOGW(TAG, "Wrong admin password");
        locked = auth_locked_s(ctx->client_ip);
        return locked ? too_many(ctx, locked) : web_error(ctx->req, 403, "wrong_password");
    }
    auth_succeeded(ctx->client_ip);
    auth_new_session(ctx);
    return ok(ctx, 200);
}

static esp_err_t post_logout(web_ctx_t *ctx)
{
    auth_end_session(ctx);
    return ok(ctx, 200);
}

// ---- Bridge --------------------------------------------------------------------------

static esp_err_t get_bridge(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, json_bridge_info());
}

static esp_err_t post_restart(web_ctx_t *ctx)
{
    restart_later("restart");
    return ok(ctx, 202);
}

static esp_err_t get_network(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, lsb_net_network_json());
}

static esp_err_t put_network(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    const cJSON *host = cJSON_GetObjectItemCaseSensitive(b, "hostname");
    const cJSON *v4 = cJSON_GetObjectItemCaseSensitive(b, "ipv4");
    esp_err_t res = ESP_OK;
    // Both are checked before either changes.
    if (host && !cJSON_IsNull(host) && !(cJSON_IsString(host) && lsb_net_hostname_valid(host->valuestring))) {
        res = web_error(ctx->req, 400, "bad_hostname");
    } else if (v4 && !cJSON_IsObject(v4)) {
        res = bad(ctx);
    } else {
        esp_err_t err = v4 ? lsb_net_set_ipv4(v4) : ESP_OK;
        if (err == ESP_OK && host) {
            err = lsb_net_set_hostname(cJSON_IsString(host) ? host->valuestring : NULL);
        }
        if (err == ESP_ERR_INVALID_ARG) {
            res = web_error(ctx->req, 400, "bad_address");
        } else if (err != ESP_OK) {
            res = web_error(ctx->req, 500, "storage");
        } else {
            res = web_json(ctx->req, 200, lsb_net_network_json());
        }
    }
    cJSON_Delete(b);
    return res;
}

static esp_err_t get_timezone(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, lsb_net_timezone_json());
}

static esp_err_t put_timezone(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(b, "auto");
    esp_err_t err = !cJSON_IsBool(a) ? ESP_ERR_INVALID_ARG
                                     : lsb_net_set_timezone(cJSON_IsTrue(a), lsb_json_str(b, "name", ""),
                                                           lsb_json_str(b, "rule", NULL));
    cJSON_Delete(b);
    if (err == ESP_ERR_INVALID_ARG) {
        return bad(ctx);
    }
    return err == ESP_OK ? web_json(ctx->req, 200, lsb_net_timezone_json()) : web_error(ctx->req, 500, "storage");
}

static void erase_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500)); // the reply goes out first
    ESP_LOGW("boot", "Erasing every setting");
    esp_err_t err = lsb_settings_erase_all();
    if (err != ESP_OK) {
        ESP_LOGE("boot", "Erasing the settings failed: %s", esp_err_to_name(err));
    }
    esp_restart();
}

static esp_err_t post_factory_reset(web_ctx_t *ctx)
{
    int locked = auth_locked_s(ctx->client_ip);
    if (locked) {
        return too_many(ctx, locked);
    }
    cJSON *b = web_read_json(ctx->req);
    const char *id = lsb_json_str(b, "bridge_id", "");
    const char *pw = lsb_json_str(b, "password", NULL);
    esp_err_t res = ESP_OK;
    if (strcasecmp(id, lsb_net_bridge_id()) != 0) {
        res = web_error(ctx->req, 400, "bad_confirm");
    } else if (auth_admin_set() && !(pw && auth_check_password(pw))) {
        auth_failed(ctx->client_ip);
        ESP_LOGW(TAG, "Erase all settings: wrong admin password");
        locked = auth_locked_s(ctx->client_ip);
        res = locked ? too_many(ctx, locked) : web_error(ctx->req, 403, "wrong_password");
    } else if (xTaskCreate(erase_task, "lsb_erase", 3072, NULL, 5, NULL) != pdPASS) {
        res = web_error(ctx->req, 503, "no_memory");
    } else {
        auth_succeeded(ctx->client_ip);
        ESP_LOGW(TAG, "Every setting will be erased");
        auth_end_all();
        res = ok(ctx, 202);
    }
    cJSON_Delete(b);
    return res;
}

// ---- MQTT ------------------------------------------------------------------------------

static esp_err_t get_mqtt(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, lsb_mqtt_config_json());
}

static esp_err_t put_mqtt(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    char why[32] = "bad_request";
    esp_err_t err = lsb_mqtt_config_put(b, why, sizeof(why));
    cJSON_Delete(b);
    if (err == ESP_OK) {
        return ok(ctx, 202);
    }
    int status = strcmp(why, "storage") == 0      ? 500
                 : strcmp(why, "needs_full") == 0 ? 409
                 : strcmp(why, "no_memory") == 0  ? 503
                                                  : 400;
    return web_error(ctx->req, status, why);
}

// ---- HomeKit -------------------------------------------------------------------------

static cJSON *homekit_json(bool open_pairing)
{
    lsb_homekit_status_t st;
    lsb_homekit_status(&st, open_pairing);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", st.enabled);
    cJSON_AddBoolToObject(o, "running", st.running);
    if (st.error) {
        cJSON_AddStringToObject(o, "error", st.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    if (st.running) {
        cJSON_AddStringToObject(o, "code", st.code);
        cJSON_AddStringToObject(o, "setup_uri", st.setup_uri);
        cJSON *qr = qr_json(st.setup_uri);
        if (qr) {
            cJSON_AddItemToObject(o, "qr", qr);
        }
    }
    cJSON_AddBoolToObject(o, "paired", st.controllers > 0);
    cJSON_AddNumberToObject(o, "controllers", st.controllers);
    return o;
}

static esp_err_t get_homekit(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, homekit_json(true));
}

static esp_err_t put_homekit(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *en = b ? cJSON_GetObjectItemCaseSensitive(b, "enabled") : NULL;
    if (!cJSON_IsBool(en)) {
        cJSON_Delete(b);
        return bad(ctx);
    }
    bool on = cJSON_IsTrue(en);
    cJSON_Delete(b);
    bool restart = false;
    if (lsb_homekit_set_enabled(on, &restart) != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    if (restart) {
        restart_later("homekit_off");
        cJSON *r = cJSON_CreateObject();
        cJSON_AddBoolToObject(r, "restart", true);
        return web_json(ctx->req, 202, r);
    }
    return web_json(ctx->req, 200, homekit_json(true));
}

static esp_err_t delete_homekit_pairings(web_ctx_t *ctx)
{
    int removed = 0;
    esp_err_t err = lsb_homekit_unpair(&removed);
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "not_running");
    }
    if (err != ESP_OK) {
        return web_error(ctx->req, 500, "failed");
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddNumberToObject(r, "removed", removed);
    cJSON_AddBoolToObject(r, "restart", true);
    return web_json(ctx->req, 200, r);
}

// ---- Firmware ------------------------------------------------------------------------

static esp_err_t get_firmware(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, lsb_ota_firmware_json());
}

// The latest release from the release source (docs/firmware-update.md).
static esp_err_t post_firmware_check(web_ctx_t *ctx)
{
    if (lsb_ota_busy()) {
        return web_error(ctx->req, 409, "busy");
    }
    cJSON *r = NULL;
    esp_err_t err = lsb_ota_check(&r);
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "offline");
    }
    if (err != ESP_OK) {
        return web_error(ctx->req, 502, "check_failed");
    }
    return web_json(ctx->req, 200, r);
}

static esp_err_t post_firmware_install(web_ctx_t *ctx)
{
    if (!lsb_net_connected()) {
        return web_error(ctx->req, 409, "offline");
    }
    esp_err_t err = lsb_ota_install_latest();
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "busy");
    }
    if (err == ESP_ERR_NO_MEM) {
        return web_error(ctx->req, 503, "no_memory");
    }
    if (err != ESP_OK) {
        return web_error(ctx->req, 502, "check_failed");
    }
    return ok(ctx, 202);
}

static esp_err_t upload_error(web_ctx_t *ctx, const char *why)
{
    // "wrong_chip ESP32-S3" carries the image's chip, "wrong_build 4MB" its flash size.
    char code[24];
    const char *space = strchr(why, ' ');
    size_t n = space ? (size_t)(space - why) : strlen(why);
    if (n >= sizeof(code)) {
        n = sizeof(code) - 1;
    }
    memcpy(code, why, n);
    code[n] = '\0';
    if (!code[0]) {
        strlcpy(code, "not_firmware", sizeof(code));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", code);
    if (!strcmp(code, "wrong_chip")) {
        cJSON_AddStringToObject(o, "image_chip", space ? space + 1 : "unknown");
        cJSON_AddStringToObject(o, "chip", lsb_ota_chip_name());
    } else if (!strcmp(code, "wrong_build")) {
        // "wrong_build 4MB": the flash size the image was built for.
        cJSON_AddStringToObject(o, "image_flash", space ? space + 1 : "unknown");
        cJSON_AddStringToObject(o, "flash", CONFIG_ESPTOOLPY_FLASHSIZE);
    }
    return web_json(ctx->req, strcmp(code, "busy") == 0 ? 409 : 400, o);
}

static esp_err_t post_firmware_upload(web_ctx_t *ctx)
{
    httpd_req_t *req = ctx->req;
    char why[48] = "";
    if (req->content_len == 0) {
        return upload_error(ctx, "not_firmware");
    }
    if (lsb_ota_upload_begin(req->content_len, why, sizeof(why)) != ESP_OK) {
        return upload_error(ctx, why);
    }
    char *buf = malloc(4096);
    if (!buf) {
        lsb_ota_upload_abort();
        return web_error(req, 503, "no_memory");
    }
    size_t left = req->content_len;
    int timeouts = 0;
    esp_err_t err = ESP_OK;
    while (left > 0) {
        int r = httpd_req_recv(req, buf, left < 4096 ? left : 4096);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (r <= 0) {
            err = ESP_FAIL;
            strlcpy(why, "upload_failed", sizeof(why));
            break;
        }
        timeouts = 0;
        err = lsb_ota_upload_write(buf, (size_t)r, why, sizeof(why));
        if (err != ESP_OK) {
            break;
        }
        left -= (size_t)r;
    }
    free(buf);
    if (err != ESP_OK) {
        lsb_ota_upload_abort();
        return upload_error(ctx, why);
    }
    if (lsb_ota_upload_end(why, sizeof(why)) != ESP_OK) {
        return upload_error(ctx, why);
    }
    return ok(ctx, 200);
}

// ---- Logs ---------------------------------------------------------------------------
// Lines newer than ?since=, oldest first, sent in batches: the log is read
// under its lock, so each batch is copied out before it goes on the wire.

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    uint32_t last;
    int n;
} log_batch_t;

static bool log_collect(const lsb_log_line_t *line, void *arg)
{
    log_batch_t *b = arg;
    char t[9];
    lsb_log_format_time(line, t);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "seq", line->seq);
    cJSON_AddStringToObject(o, "t", t);
    char lv[2] = {line->level, 0};
    cJSON_AddStringToObject(o, "lv", lv);
    cJSON_AddStringToObject(o, "tag", line->tag);
    cJSON_AddStringToObject(o, "msg", line->msg);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!s) {
        return false;
    }
    size_t l = strlen(s);
    if (b->len + l + 2 > b->cap) {
        free(s);
        return false;
    }
    if (b->len || b->n) {
        b->buf[b->len++] = ',';
    }
    memcpy(b->buf + b->len, s, l);
    b->len += l;
    free(s);
    b->last = line->seq;
    b->n++;
    return true;
}

static esp_err_t get_logs(web_ctx_t *ctx)
{
    httpd_req_t *req = ctx->req;
    uint32_t since = 0;
    char q[32], v[12];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "since", v, sizeof(v)) == ESP_OK) {
        since = (uint32_t)strtoul(v, NULL, 10);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    log_batch_t b = {.cap = 4096};
    b.buf = malloc(b.cap);
    if (!b.buf) {
        return web_error(req, 503, "no_memory");
    }
    esp_err_t err = httpd_resp_send_chunk(req, "{\"lines\":[", HTTPD_RESP_USE_STRLEN);
    while (err == ESP_OK) {
        b.len = 0;
        int before = b.n;
        b.last = since;
        lsb_log_since(since, log_collect, &b);
        if (b.n == before) {
            break;
        }
        since = b.last;
        err = httpd_resp_send_chunk(req, b.buf, b.len);
    }
    free(b.buf);
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, "]}", 2);
    }
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    return err;
}

// ---- Lamps ---------------------------------------------------------------------------

static esp_err_t lamp_reply(web_ctx_t *ctx, int status, const lsb_lamp_t *l)
{
    return web_json(ctx->req, status, json_lamp(l));
}

static esp_err_t get_lamps(web_ctx_t *ctx)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "lamps");
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        cJSON_Delete(o);
        return web_error(ctx->req, 503, "no_memory");
    }
    for (int i = 0; lsb_lamp_get(i, l); i++) {
        cJSON_AddItemToArray(arr, json_lamp(l));
    }
    free(l);
    cJSON_AddNumberToObject(o, "max", LSB_LAMP_MAX);
    return web_json(ctx->req, 200, o);
}

static bool parse_codec(const cJSON *b, const char *field, bool encodable_only, lsb_codec_t *out)
{
    const char *name = lsb_json_str(b, field, NULL);
    if (!name) {
        return false;
    }
    lsb_codec_t c = lsb_codec_from_name(name);
    if (c >= LSB_CODEC_COUNT || (encodable_only && !lsb_codec_info(c)->encodable)) {
        return false;
    }
    *out = c;
    return true;
}

// The index field: absent keeps `def`; false for a bad one.
static bool parse_index(const cJSON *b, int def, int *out)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(b, "index");
    if (!it) {
        *out = def;
        return true;
    }
    if (!cJSON_IsNumber(it) || it->valuedouble < 0 || it->valuedouble > 255) {
        return false;
    }
    *out = (int)it->valuedouble;
    return true;
}

static bool parse_sender(const cJSON *o, lsb_sender_t *out)
{
    int index;
    return cJSON_IsObject(o) && parse_codec(o, "codec", false, &out->codec) &&
           json_parse_id(cJSON_GetObjectItemCaseSensitive(o, "id"), &out->id) && parse_index(o, -1, &index) &&
           index >= 0 && (out->index = (uint8_t)index, true);
}

static esp_err_t post_lamps(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    lsb_codec_t codec;
    uint32_t id = 0;
    int index;
    const cJSON *idj = cJSON_GetObjectItemCaseSensitive(b, "id");
    if (!b || !parse_codec(b, "codec", true, &codec)) {
        cJSON_Delete(b);
        return web_error(ctx->req, 400, b ? "bad_codec" : "bad_request");
    }
    if ((idj && !cJSON_IsNull(idj) && !json_parse_id(idj, &id)) || !parse_index(b, 1, &index)) {
        cJSON_Delete(b);
        return bad(ctx);
    }
    char name[LSB_NAME_MAX + 1];
    utf8_copy(name, sizeof(name), lsb_json_str(b, "name", ""));
    cJSON_Delete(b);
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return web_error(ctx->req, 503, "no_memory");
    }
    esp_err_t err = lsb_lamp_add(name, codec, id, (uint8_t)index, l);
    esp_err_t res = err == ESP_OK            ? lamp_reply(ctx, 201, l)
                    : err == ESP_ERR_NO_MEM ? web_error(ctx->req, 409, "lamp_limit")
                                            : web_error(ctx->req, 500, "storage");
    free(l);
    return res;
}

static esp_err_t put_lamp(web_ctx_t *ctx, const char *uid)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    lsb_lamp_edit_t e = {.index = -1};
    bool okay = true;
    char name[LSB_NAME_MAX + 1];
    const char *in = lsb_json_str(b, "name", NULL);
    if (in) {
        utf8_copy(name, sizeof(name), in);
        e.name = name;
        okay &= name[0] != '\0';
    }
    if (cJSON_GetObjectItemCaseSensitive(b, "codec")) {
        e.set_codec = parse_codec(b, "codec", true, &e.codec);
        if (!e.set_codec) {
            cJSON_Delete(b);
            return web_error(ctx->req, 400, "bad_codec");
        }
    }
    const cJSON *idj = cJSON_GetObjectItemCaseSensitive(b, "id");
    if (idj) {
        e.set_id = json_parse_id(idj, &e.id);
        okay &= e.set_id;
    }
    okay &= parse_index(b, -1, &e.index);
    e.ct_min_k = (int)lsb_json_num(b, "ct_min_k", 0);
    e.ct_max_k = (int)lsb_json_num(b, "ct_max_k", 0);
    e.tx_ms = (int)lsb_json_num(b, "tx_ms", 0);
    okay &= e.ct_min_k >= 0 && e.ct_max_k >= 0 && e.tx_ms >= 0;
    const cJSON *follow = cJSON_GetObjectItemCaseSensitive(b, "follow");
    if (follow) {
        e.set_follow = true;
        okay &= cJSON_IsArray(follow) && cJSON_GetArraySize(follow) <= LSB_FOLLOW_MAX;
        const cJSON *it;
        cJSON_ArrayForEach(it, follow)
        {
            if (!okay || !parse_sender(it, &e.follow[e.n_follow])) {
                okay = false;
                break;
            }
            e.n_follow++;
        }
    }
    esp_err_t res;
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!okay) {
        res = bad(ctx);
    } else if (!l) {
        res = web_error(ctx->req, 503, "no_memory");
    } else {
        esp_err_t err = lsb_lamp_update(uid, &e, l);
        res = err == ESP_OK                ? lamp_reply(ctx, 200, l)
              : err == ESP_ERR_NOT_FOUND   ? web_error(ctx->req, 404, "not_found")
              : err == ESP_ERR_INVALID_ARG ? bad(ctx)
                                           : web_error(ctx->req, 500, "storage");
    }
    free(l);
    cJSON_Delete(b);
    return res;
}

static esp_err_t lamp_command(web_ctx_t *ctx, const char *uid)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    lsb_lamp_cmd_t c = {.on = -1};
    bool okay = true;
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(b, "on");
    if (on) {
        okay &= cJSON_IsBool(on);
        c.on = cJSON_IsTrue(on) ? 1 : 0;
    }
    const cJSON *bri = cJSON_GetObjectItemCaseSensitive(b, "brightness");
    if (bri) {
        okay &= cJSON_IsNumber(bri) && bri->valuedouble >= 1 && bri->valuedouble <= 100;
        c.brightness = okay ? (int)(bri->valuedouble + 0.5) : 0;
    }
    const cJSON *ct = cJSON_GetObjectItemCaseSensitive(b, "ct_k");
    if (ct) {
        okay &= cJSON_IsNumber(ct) && ct->valuedouble >= 1000 && ct->valuedouble <= 10000;
        c.ct_k = okay ? (int)ct->valuedouble : 0;
    }
    const cJSON *night = cJSON_GetObjectItemCaseSensitive(b, "night");
    if (night) {
        okay &= cJSON_IsTrue(night);
        c.night = true;
    }
    // A scene sets power, brightness and colour temperature itself: alone.
    const cJSON *sc = cJSON_GetObjectItemCaseSensitive(b, "scene");
    int scene = -1;
    if (sc) {
        scene = cJSON_IsString(sc) ? lsb_lamp_scene_find(sc->valuestring) : -1;
        okay &= scene >= 0 && !on && !bri && !ct && !night;
    }
    okay &= on || bri || ct || night || sc;
    cJSON_Delete(b);
    if (!okay) {
        return bad(ctx);
    }
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return web_error(ctx->req, 503, "no_memory");
    }
    esp_err_t err = scene >= 0 ? lsb_lamp_scene(uid, scene, l) : lsb_lamp_command(uid, &c, l);
    esp_err_t res = err == ESP_OK                  ? lamp_reply(ctx, 202, l)
                    : err == ESP_ERR_NOT_FOUND     ? web_error(ctx->req, 404, "not_found")
                    : err == ESP_ERR_NOT_SUPPORTED ? web_error(ctx->req, 409, "unsupported")
                                                   : bad(ctx);
    free(l);
    return res;
}

static esp_err_t lamp_follow(web_ctx_t *ctx, const char *uid)
{
    cJSON *b = web_read_json(ctx->req);
    lsb_sender_t s;
    bool okay = b && parse_sender(b, &s);
    cJSON_Delete(b);
    if (!okay) {
        return bad(ctx);
    }
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return web_error(ctx->req, 503, "no_memory");
    }
    esp_err_t err = lsb_lamp_follow(uid, &s, l);
    esp_err_t res = err == ESP_OK              ? lamp_reply(ctx, 200, l)
                    : err == ESP_ERR_NOT_FOUND ? web_error(ctx->req, 404, "not_found")
                    : err == ESP_ERR_NO_MEM    ? web_error(ctx->req, 409, "follow_limit")
                                               : web_error(ctx->req, 500, "storage");
    free(l);
    return res;
}

static esp_err_t simple_result(web_ctx_t *ctx, esp_err_t err)
{
    return err == ESP_OK              ? ok(ctx, 202)
           : err == ESP_ERR_NOT_FOUND ? web_error(ctx->req, 404, "not_found")
                                      : web_error(ctx->req, 409, "busy");
}

static esp_err_t lamps_path(web_ctx_t *ctx)
{
    // lamps/<uid>[/<action>]
    const char *rest = ctx->path + 6;
    const char *slash = strchr(rest, '/');
    size_t n = slash ? (size_t)(slash - rest) : strlen(rest);
    const char *action = slash ? slash + 1 : "";
    char uid[LSB_UID_LEN];
    if (n == 0 || n >= sizeof(uid)) {
        return web_error(ctx->req, 404, "not_found");
    }
    memcpy(uid, rest, n);
    uid[n] = '\0';
    int m = ctx->req->method;
    if (!action[0] && m == HTTP_PUT) {
        return put_lamp(ctx, uid);
    }
    if (!action[0] && m == HTTP_DELETE) {
        return lsb_lamp_remove(uid) == ESP_OK ? ok(ctx, 200) : web_error(ctx->req, 404, "not_found");
    }
    if (m != HTTP_POST) {
        return web_error(ctx->req, action[0] ? 405 : 404, action[0] ? "bad_method" : "not_found");
    }
    if (!strcmp(action, "command")) {
        return lamp_command(ctx, uid);
    }
    if (!strcmp(action, "pair")) {
        return simple_result(ctx, lsb_lamp_pair(uid));
    }
    if (!strcmp(action, "unpair")) {
        return simple_result(ctx, lsb_lamp_unpair(uid));
    }
    if (!strcmp(action, "blink")) {
        return simple_result(ctx, lsb_lamp_blink(uid));
    }
    if (!strcmp(action, "follow")) {
        return lamp_follow(ctx, uid);
    }
    return web_error(ctx->req, 404, "not_found");
}

// ---- Pairing ------------------------------------------------------------------------

static cJSON *pairing_json(const lsb_pairing_t *p, bool full)
{
    cJSON *o = cJSON_CreateObject();
    if (full) {
        cJSON_AddStringToObject(o, "phase", lsb_pairing_phase_name(p->phase));
        if (p->phase == LSB_PAIRING_IDLE) {
            return o;
        }
        cJSON_AddStringToObject(o, "family", p->family);
    }
    cJSON_AddNumberToObject(o, "id", p->id);
    cJSON_AddNumberToObject(o, "index", p->index);
    cJSON *codecs = cJSON_AddArrayToObject(o, "codecs");
    for (int i = 0; i < p->n_codecs; i++) {
        cJSON_AddItemToArray(codecs, cJSON_CreateString(lsb_codec_info(p->codecs[i])->name));
    }
    if (full) {
        cJSON_AddNumberToObject(o, "remaining_s", p->remaining_s);
        cJSON_AddNumberToObject(o, "rounds", p->rounds);
    } else {
        cJSON_AddNumberToObject(o, "seconds", LSB_PAIRING_SECONDS);
    }
    return o;
}

static esp_err_t post_pairing(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const char *family = lsb_json_str(b, "family", "");
    lsb_pairing_t p;
    esp_err_t err = lsb_pairing_start(family, &p);
    cJSON_Delete(b);
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "busy");
    }
    if (err != ESP_OK) {
        return web_error(ctx->req, 400, "bad_family");
    }
    return web_json(ctx->req, 202, pairing_json(&p, false));
}

static esp_err_t get_pairing(web_ctx_t *ctx)
{
    lsb_pairing_t p;
    lsb_pairing_get(&p);
    return web_json(ctx->req, 200, pairing_json(&p, true));
}

static esp_err_t delete_pairing(web_ctx_t *ctx)
{
    lsb_pairing_cancel();
    return ok(ctx, 200);
}

static esp_err_t post_pairing_test(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    lsb_codec_t c;
    bool okay = b && parse_codec(b, "codec", true, &c);
    cJSON_Delete(b);
    if (!okay) {
        return web_error(ctx->req, 400, "bad_codec");
    }
    esp_err_t err = lsb_pairing_test(c);
    return err == ESP_OK                   ? ok(ctx, 202)
           : err == ESP_ERR_INVALID_STATE ? web_error(ctx->req, 409, "no_pairing")
                                          : web_error(ctx->req, 400, "bad_codec");
}

static esp_err_t post_pairing_finish(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    lsb_codec_t c;
    bool okay = b && parse_codec(b, "codec", true, &c);
    char name[LSB_NAME_MAX + 1];
    utf8_copy(name, sizeof(name), lsb_json_str(b, "name", ""));
    cJSON_Delete(b);
    if (!okay) {
        return web_error(ctx->req, 400, "bad_codec");
    }
    lsb_lamp_t *l = malloc(sizeof(*l));
    if (!l) {
        return web_error(ctx->req, 503, "no_memory");
    }
    esp_err_t err = lsb_pairing_finish(c, name, l);
    esp_err_t res = err == ESP_OK                  ? lamp_reply(ctx, 201, l)
                    : err == ESP_ERR_INVALID_STATE ? web_error(ctx->req, 409, "no_pairing")
                    : err == ESP_ERR_INVALID_ARG   ? web_error(ctx->req, 400, "bad_codec")
                    : err == ESP_ERR_NO_MEM        ? web_error(ctx->req, 409, "lamp_limit")
                                                   : web_error(ctx->req, 500, "storage");
    free(l);
    return res;
}

// ---- Listening ------------------------------------------------------------------------

static const char *op_name(lsb_op_t op)
{
    switch (op) {
    case LSB_OP_ON: return "on";
    case LSB_OP_OFF: return "off";
    case LSB_OP_BRIGHTNESS: return "brightness";
    case LSB_OP_CT: return "ct";
    case LSB_OP_COLD_WARM: return "cold_warm";
    case LSB_OP_NIGHT: return "night";
    case LSB_OP_PAIR: return "pair";
    case LSB_OP_UNPAIR: return "unpair";
    default: return "other";
    }
}

static esp_err_t post_listen(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    int seconds = (int)lsb_json_num(b, "seconds", 60);
    cJSON_Delete(b);
    return lsb_listen_start(seconds) == ESP_OK ? ok(ctx, 202) : bad(ctx);
}

static esp_err_t get_listen(web_ctx_t *ctx)
{
    lsb_heard_t *heard = malloc(sizeof(lsb_heard_t) * LSB_HEARD_MAX);
    lsb_raw_t *raw = malloc(sizeof(lsb_raw_t) * LSB_RAW_MAX);
    if (!heard || !raw) {
        free(heard);
        free(raw);
        return web_error(ctx->req, 503, "no_memory");
    }
    int remaining;
    bool running = lsb_listen_running(&remaining);
    int nh = lsb_listen_heard(heard, LSB_HEARD_MAX);
    int nr = lsb_listen_raw(raw, LSB_RAW_MAX);
    int64_t now = esp_timer_get_time() / 1000;

    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "running", running);
    cJSON_AddNumberToObject(o, "remaining_s", remaining);
    cJSON *ha = cJSON_AddArrayToObject(o, "heard");
    for (int i = 0; i < nh; i++) {
        const lsb_heard_t *h = &heard[i];
        cJSON *e = json_sender(&h->sender);
        cJSON_AddBoolToObject(e, "encodable", lsb_codec_info(h->sender.codec)->encodable);
        cJSON_AddStringToObject(e, "last_op", op_name(h->last_op));
        cJSON_AddNumberToObject(e, "cmd", h->cmd);
        cJSON_AddNumberToObject(e, "count", h->count);
        cJSON_AddNumberToObject(e, "rssi", h->rssi);
        cJSON_AddNumberToObject(e, "age_s", (double)((now - h->last_ms) / 1000));
        char uid[LSB_UID_LEN];
        if (lsb_lamp_find_sender(&h->sender, uid)) {
            cJSON_AddStringToObject(e, "lamp_uid", uid);
        } else {
            cJSON_AddNullToObject(e, "lamp_uid");
        }
        cJSON_AddItemToArray(ha, e);
    }
    cJSON *ra = cJSON_AddArrayToObject(o, "raw");
    for (int i = 0; i < nr; i++) {
        const lsb_raw_t *r = &raw[i];
        cJSON *e = cJSON_CreateObject();
        char addr[18];
        snprintf(addr, sizeof(addr), "%02X:%02X:%02X:%02X:%02X:%02X", r->addr[0], r->addr[1], r->addr[2], r->addr[3],
                 r->addr[4], r->addr[5]);
        cJSON_AddStringToObject(e, "addr", addr);
        cJSON_AddNumberToObject(e, "rssi", r->rssi);
        cJSON_AddNumberToObject(e, "count", r->count);
        cJSON_AddNumberToObject(e, "age_s", (double)((now - r->last_ms) / 1000));
        char hex[2 * sizeof(r->data) + 1];
        for (int k = 0; k < r->len; k++) {
            snprintf(&hex[2 * k], 3, "%02x", r->data[k]);
        }
        hex[2 * r->len] = '\0';
        cJSON_AddStringToObject(e, "data", hex);
        cJSON_AddItemToArray(ra, e);
    }
    free(heard);
    free(raw);
    return web_json(ctx->req, 200, o);
}

static esp_err_t delete_listen(web_ctx_t *ctx)
{
    lsb_listen_stop();
    return ok(ctx, 200);
}

// ---- Dispatch ------------------------------------------------------------------------------

typedef struct {
    int method;
    const char *path;
    access_t access;
    handler_t fn;
} route_t;

static const route_t ROUTES[] = {
    {HTTP_GET, "info", ACC_OPEN, get_info},
    {HTTP_GET, "reach", ACC_OPEN, get_reach},
    {HTTP_GET, "lang", ACC_OPEN, get_lang},
    {HTTP_PUT, "lang", ACC_SETUP_OPEN, put_lang},
    {HTTP_PUT, "time", ACC_SETUP_OPEN, put_time},
    {HTTP_POST, "wifi/scan", ACC_WIFI, post_wifi_scan},
    {HTTP_GET, "wifi/scan", ACC_WIFI, get_wifi_scan},
    {HTTP_POST, "wifi/connect", ACC_WIFI, post_wifi_connect},
    {HTTP_GET, "wifi/status", ACC_WIFI, get_wifi_status},
    {HTTP_POST, "setup/finish", ACC_SETUP_ONLY, post_setup_finish},
    {HTTP_POST, "admin/password", ACC_OPEN, post_admin_password},
    {HTTP_POST, "admin/decline", ACC_OPEN, post_admin_decline},
    {HTTP_DELETE, "admin/password", ACC_SESSION, delete_admin_password},
    {HTTP_POST, "login", ACC_OPEN, post_login},
    {HTTP_POST, "logout", ACC_OPEN, post_logout},
    {HTTP_GET, "lamps", ACC_SESSION, get_lamps},
    {HTTP_POST, "lamps", ACC_SESSION, post_lamps},
    {HTTP_POST, "pairing", ACC_SESSION, post_pairing},
    {HTTP_GET, "pairing", ACC_SESSION, get_pairing},
    {HTTP_DELETE, "pairing", ACC_SESSION, delete_pairing},
    {HTTP_POST, "pairing/test", ACC_SESSION, post_pairing_test},
    {HTTP_POST, "pairing/finish", ACC_SESSION, post_pairing_finish},
    {HTTP_POST, "listen", ACC_SESSION, post_listen},
    {HTTP_GET, "listen", ACC_SESSION, get_listen},
    {HTTP_DELETE, "listen", ACC_SESSION, delete_listen},
    {HTTP_GET, "bridge", ACC_SESSION, get_bridge},
    {HTTP_POST, "restart", ACC_SESSION, post_restart},
    {HTTP_GET, "logs", ACC_SESSION, get_logs},
    {HTTP_GET, "mqtt", ACC_SESSION, get_mqtt},
    {HTTP_PUT, "mqtt", ACC_SESSION, put_mqtt},
    {HTTP_GET, "homekit", ACC_SESSION, get_homekit},
    {HTTP_PUT, "homekit", ACC_SESSION, put_homekit},
    {HTTP_DELETE, "homekit/pairings", ACC_SESSION, delete_homekit_pairings},
    {HTTP_GET, "firmware", ACC_SESSION, get_firmware},
    {HTTP_POST, "firmware/check", ACC_SESSION, post_firmware_check},
    {HTTP_POST, "firmware/install", ACC_SESSION, post_firmware_install},
    {HTTP_POST, "firmware/upload", ACC_SESSION, post_firmware_upload},
    {HTTP_POST, "factory-reset", ACC_SESSION, post_factory_reset},
    {HTTP_GET, "network", ACC_SESSION, get_network},
    {HTTP_PUT, "network", ACC_SESSION, put_network},
    {HTTP_GET, "timezone", ACC_SESSION, get_timezone},
    {HTTP_PUT, "timezone", ACC_SESSION, put_timezone},
};

static esp_err_t check_access(web_ctx_t *ctx, access_t a)
{
    switch (a) {
    case ACC_OPEN:
        return ESP_OK;
    case ACC_SESSION:
        if (!ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_SETUP_OPEN:
        if (!ctx->setup && !ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_SETUP_SESSION:
        if (!ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_SETUP_ONLY:
        if (!ctx->setup) {
            web_error(ctx->req, 403, "setup_finished");
            return ESP_FAIL;
        }
        if (!ctx->hotspot && !ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_WIFI:
        // Change Network after setup runs from the settings pages, on
        // either side.
        if (ctx->setup && !ctx->hotspot) {
            web_error(ctx->req, 403, "hotspot_only");
            return ESP_FAIL;
        }
        if (!ctx->setup && !ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    }
    return ESP_FAIL;
}

esp_err_t api_dispatch(web_ctx_t *ctx)
{
    bool path_known = false;
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        const route_t *r = &ROUTES[i];
        if (strcmp(r->path, ctx->path) != 0) {
            continue;
        }
        path_known = true;
        if (r->method != ctx->req->method) {
            continue;
        }
        if (check_access(ctx, r->access) != ESP_OK) {
            return ESP_OK;
        }
        return r->fn(ctx);
    }
    if (path_known) {
        return web_error(ctx->req, 405, "bad_method");
    }
    if (!strncmp(ctx->path, "lamps/", 6) && ctx->path[6]) {
        if (check_access(ctx, ACC_SESSION) != ESP_OK) {
            return ESP_OK;
        }
        return lamps_path(ctx);
    }
    return web_error(ctx->req, 404, "not_found");
}
