// SPDX-License-Identifier: GPL-3.0-or-later
//
// Firmware updates (docs/http-api.md#firmware), downloaded from the
// project's release.json or uploaded from the page. A new image is written
// to the other OTA slot; ESP-IDF checks its signature against the project
// key before the boot slot changes (signed apps, checked on update). It
// then runs on trial: unless it reaches Wi-Fi and starts Bluetooth within
// five minutes, the bootloader goes back to the previous one.

#include "lsb_ota.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lsb_ble.h"
#include "lsb_net.h"
#include "lsb_ota_rules.h"
#include "lsb_settings.h"
#include "lsb_settings_doc.h"
#include "sdkconfig.h"

static const char *TAG = "ota";

#define SELF_TEST_MS (5 * 60 * 1000)
#define SELF_TEST_STACK 4096
#define HEADER_BYTES (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
// release.json lists the app images only, so it stays small.
#define CHECK_MAX_BODY (16 * 1024)
#define USER_AGENT "LampSmartBridge32"

static struct {
    lsb_ota_phase_t phase;
    int pct;
    char error[20];
    char version[32];
    bool busy;
    bool trial;
    char previous[32];
    lsb_ota_listener_t listener;
    void *listener_ctx;

    // An upload in progress.
    const esp_partition_t *part;
    esp_ota_handle_t handle;
    bool begun;
    size_t total;
    size_t written;
    uint8_t head[HEADER_BYTES];
    size_t head_len;

    // The last release check.
    char latest[32];
    char asset_url[256];
    size_t asset_size; // from release.json; 0 when it doesn't say
} s;

const char *lsb_ota_build_name(void)
{
    return CONFIG_LSB_OTA_BUILD;
}

const char *lsb_ota_chip_name(void)
{
#if CONFIG_IDF_TARGET_ESP32
    return "ESP32";
#elif CONFIG_IDF_TARGET_ESP32S3
    return "ESP32-S3";
#elif CONFIG_IDF_TARGET_ESP32C6
    return "ESP32-C6";
#else
    return CONFIG_IDF_TARGET;
#endif
}

// The chip an image was built for, named as lsb_ota_chip_name() names ours.
static const char *chip_name_for(uint16_t id)
{
    switch (id) {
    case ESP_CHIP_ID_ESP32:
        return "ESP32";
    case ESP_CHIP_ID_ESP32S2:
        return "ESP32-S2";
    case ESP_CHIP_ID_ESP32C3:
        return "ESP32-C3";
    case ESP_CHIP_ID_ESP32S3:
        return "ESP32-S3";
    case ESP_CHIP_ID_ESP32C6:
        return "ESP32-C6";
    case ESP_CHIP_ID_ESP32H2:
        return "ESP32-H2";
    default:
        return "unknown";
    }
}

const char *lsb_ota_version(void)
{
    return esp_app_get_description()->version;
}

static const char *phase_name(lsb_ota_phase_t p)
{
    static const char *names[] = {"idle", "download", "upload", "verify", "restart", "confirm", "done", "rejected"};
    return p <= LSB_OTA_REJECTED ? names[p] : "idle";
}

void lsb_ota_set_listener(lsb_ota_listener_t cb, void *ctx)
{
    s.listener_ctx = ctx;
    s.listener = cb;
}

static void notify(void)
{
    if (s.listener) {
        s.listener(s.listener_ctx);
    }
}

static void set_phase(lsb_ota_phase_t phase, const char *error)
{
    s.phase = phase;
    strlcpy(s.error, error ? error : "", sizeof(s.error));
    notify();
}

static void set_pct(size_t done, size_t total)
{
    int pct = total ? (int)((uint64_t)done * 100 / total) : -1;
    if (pct > 100) {
        pct = 100;
    }
    if (pct != s.pct) {
        s.pct = pct;
        if (pct % 2 == 0 || pct == 100) {
            notify();
        }
    }
}

bool lsb_ota_busy(void)
{
    return s.busy;
}

cJSON *lsb_ota_progress_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "phase", phase_name(s.phase));
    // A download whose size is unknown has no percentage (pct < 0).
    if ((s.phase == LSB_OTA_DOWNLOAD || s.phase == LSB_OTA_UPLOAD) && s.pct >= 0) {
        cJSON_AddNumberToObject(o, "pct", s.pct);
    } else {
        cJSON_AddNullToObject(o, "pct");
    }
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    if (s.version[0]) {
        cJSON_AddStringToObject(o, "version", s.version);
    } else {
        cJSON_AddNullToObject(o, "version");
    }
    return o;
}

cJSON *lsb_ota_firmware_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", lsb_ota_version());
    cJSON_AddStringToObject(o, "slot", esp_ota_get_running_partition()->label);
    if (s.previous[0]) {
        cJSON_AddStringToObject(o, "previous", s.previous);
    } else {
        cJSON_AddNullToObject(o, "previous");
    }
    char source[96];
    otar_source_name(CONFIG_LSB_OTA_URL, source, sizeof(source));
    cJSON_AddStringToObject(o, "source", source);
    cJSON_AddStringToObject(o, "chip", lsb_ota_chip_name());
    cJSON_AddStringToObject(o, "build", lsb_ota_build_name());
    cJSON_AddItemToObject(o, "ota", lsb_ota_progress_json());
    return o;
}

void lsb_ota_boot(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        s.trial = true;
        s.phase = LSB_OTA_CONFIRM;
        strlcpy(s.version, lsb_ota_version(), sizeof(s.version));
        ESP_LOGI(TAG, "Version %s is on trial until its self-test passes", lsb_ota_version());
    }
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    esp_app_desc_t d;
    if (other && esp_ota_get_partition_description(other, &d) == ESP_OK) {
        esp_ota_img_states_t ost;
        if (esp_ota_get_state_partition(other, &ost) != ESP_OK ||
            (ost != ESP_OTA_IMG_INVALID && ost != ESP_OTA_IMG_ABORTED)) {
            strlcpy(s.previous, d.version, sizeof(s.previous));
        }
    }
}

static void self_test_task(void *arg)
{
    (void)arg;
    char ssid[33];
    bool need_wifi = lsb_net_saved_ssid(ssid, sizeof(ssid));
    int64_t deadline = esp_timer_get_time() / 1000 + SELF_TEST_MS;
    ESP_LOGI(TAG, "Self-test: waiting for Wi-Fi and Bluetooth");
    while (esp_timer_get_time() / 1000 < deadline) {
        if ((!need_wifi || lsb_net_connected()) && lsb_ble_ready()) {
            esp_ota_mark_app_valid_cancel_rollback();
            s.trial = false;
            ESP_LOGI(TAG, "Self-test passed; version %s is kept (%u bytes of stack left)", lsb_ota_version(),
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
            set_phase(LSB_OTA_DONE, NULL);
            vTaskDelete(NULL);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
    ESP_LOGE(TAG, "Self-test failed: %s; going back to the previous version",
             need_wifi && !lsb_net_connected() ? "no Wi-Fi" : "Bluetooth didn't start");
    lsb_sys_set_restart_reason("rollback");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_ota_mark_app_invalid_rollback_and_reboot();
    vTaskDelete(NULL);
}

void lsb_ota_self_test_start(void)
{
    if (s.trial) {
        xTaskCreate(self_test_task, "lsb_selftest", SELF_TEST_STACK, NULL, 3, NULL);
    }
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static void restart_soon(void)
{
    set_phase(LSB_OTA_RESTART, NULL);
    xTaskCreate(restart_task, "lsb_ota_rst", 2048, NULL, 5, NULL);
}

// An image ESP-IDF refused after it was written: tell an unsigned one from
// one whose signature doesn't match, by the length the signature adds.
static const char *refusal(size_t total)
{
#if CONFIG_SECURE_SIGNED_APPS_ECDSA_SCHEME
    bool unsigned_image = total % 16 == 0; // signed: + 68-byte block
#else
    bool unsigned_image = total % 4096 != 0; // signed: padded, + 4 KB signature sector
#endif
    return unsigned_image ? "unsigned" : "bad_signature";
}

// ---- Upload ------------------------------------------------------------------------------

esp_err_t lsb_ota_upload_begin(size_t size, char *err, size_t err_len)
{
    if (s.busy) {
        strlcpy(err, "busy", err_len);
        return ESP_ERR_INVALID_STATE;
    }
    s.part = esp_ota_get_next_update_partition(NULL);
    if (!s.part || size < HEADER_BYTES || size > s.part->size) {
        strlcpy(err, "not_firmware", err_len);
        return ESP_ERR_INVALID_SIZE;
    }
    s.busy = true;
    s.begun = false;
    s.total = size;
    s.written = 0;
    s.head_len = 0;
    s.pct = 0;
    s.version[0] = '\0';
    ESP_LOGI(TAG, "Upload started (%u bytes)", (unsigned)size);
    set_phase(LSB_OTA_UPLOAD, NULL);
    return ESP_OK;
}

static esp_err_t reject(char *err, size_t err_len, const char *code, const char *detail)
{
    if (detail) {
        snprintf(err, err_len, "%s %s", code, detail);
    } else {
        strlcpy(err, code, err_len);
    }
    ESP_LOGW(TAG, "Image rejected: %s", err);
    set_phase(LSB_OTA_REJECTED, code);
    return ESP_FAIL;
}

// The flash size a build is made for, as its image header records it. The
// 4 MB and 8 MB ESP32 builds differ in partition layout, so one must not
// replace the other.
static const char *flash_size_name(uint8_t spi_size)
{
    switch (spi_size) {
    case ESP_IMAGE_FLASH_SIZE_1MB:
        return "1MB";
    case ESP_IMAGE_FLASH_SIZE_2MB:
        return "2MB";
    case ESP_IMAGE_FLASH_SIZE_4MB:
        return "4MB";
    case ESP_IMAGE_FLASH_SIZE_8MB:
        return "8MB";
    case ESP_IMAGE_FLASH_SIZE_16MB:
        return "16MB";
    case ESP_IMAGE_FLASH_SIZE_32MB:
        return "32MB";
    default:
        return "?";
    }
}

static esp_err_t check_head(char *err, size_t err_len)
{
    const esp_image_header_t *h = (const esp_image_header_t *)s.head;
    const esp_app_desc_t *d = (const esp_app_desc_t *)(s.head + sizeof(esp_image_header_t) +
                                                       sizeof(esp_image_segment_header_t));
    if (h->magic != ESP_IMAGE_HEADER_MAGIC || d->magic_word != ESP_APP_DESC_MAGIC_WORD) {
        return reject(err, err_len, "not_firmware", NULL);
    }
    if (h->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) {
        return reject(err, err_len, "wrong_chip", chip_name_for(h->chip_id));
    }
    if (strncmp(d->project_name, "lampsmartbridge32", sizeof(d->project_name)) != 0) {
        return reject(err, err_len, "not_firmware", NULL);
    }
    const char *img_flash = flash_size_name(h->spi_size);
    if (strcmp(img_flash, CONFIG_ESPTOOLPY_FLASHSIZE) != 0) {
        char detail[16];
        snprintf(detail, sizeof(detail), "%s", img_flash);
        return reject(err, err_len, "wrong_build", detail);
    }
    strlcpy(s.version, d->version, sizeof(s.version));
    ESP_LOGI(TAG, "Image is version %s for %s", s.version, lsb_ota_chip_name());
    notify();
    return ESP_OK;
}

esp_err_t lsb_ota_upload_write(const void *data, size_t len, char *err, size_t err_len)
{
    if (!s.busy || s.phase != LSB_OTA_UPLOAD) {
        strlcpy(err, "busy", err_len);
        return ESP_ERR_INVALID_STATE;
    }
    const uint8_t *p = data;
    if (!s.begun) {
        size_t take = HEADER_BYTES - s.head_len;
        if (take > len) {
            take = len;
        }
        memcpy(s.head + s.head_len, p, take);
        s.head_len += take;
        p += take;
        len -= take;
        if (s.head_len < HEADER_BYTES) {
            return ESP_OK;
        }
        if (check_head(err, err_len) != ESP_OK) {
            return ESP_FAIL;
        }
        if (esp_ota_begin(s.part, OTA_WITH_SEQUENTIAL_WRITES, &s.handle) != ESP_OK) {
            return reject(err, err_len, "not_firmware", NULL);
        }
        s.begun = true;
        if (esp_ota_write(s.handle, s.head, HEADER_BYTES) != ESP_OK) {
            return reject(err, err_len, "not_firmware", NULL);
        }
        s.written = HEADER_BYTES;
    }
    if (len && esp_ota_write(s.handle, p, len) != ESP_OK) {
        return reject(err, err_len, "not_firmware", NULL);
    }
    s.written += len;
    set_pct(s.written, s.total);
    return ESP_OK;
}

void lsb_ota_upload_abort(void)
{
    if (s.begun) {
        esp_ota_abort(s.handle);
    }
    s.begun = false;
    s.busy = false;
    if (s.phase == LSB_OTA_UPLOAD) {
        set_phase(LSB_OTA_IDLE, NULL);
    }
}

esp_err_t lsb_ota_upload_end(char *err, size_t err_len)
{
    if (!s.begun || s.written != s.total) {
        lsb_ota_upload_abort();
        strlcpy(err, "not_firmware", err_len);
        return ESP_FAIL;
    }
    set_phase(LSB_OTA_VERIFY, NULL);
    esp_err_t e = esp_ota_end(s.handle);
    s.begun = false;
    if (e == ESP_OK) {
        e = esp_ota_set_boot_partition(s.part);
    }
    if (e != ESP_OK) {
        s.busy = false;
        return reject(err, err_len, e == ESP_ERR_OTA_VALIDATE_FAILED ? refusal(s.total) : "not_firmware", NULL);
    }
    ESP_LOGI(TAG, "Signature checked; restarting into %s", s.version);
    lsb_sys_set_restart_reason("update");
    restart_soon();
    return ESP_OK;
}


// ---- Releases --------------------------------------------------------------------------
//
// The bridge reads CONFIG_LSB_OTA_URL, a release in the shape of GitHub's
// API cut to what it needs: tag_name, body and assets (name,
// browser_download_url, size). Official builds read the project site's
// copy, which the Pages workflow makes from the latest release
// (docs/firmware-update.md). Images are verified against the signing key
// whatever the server, so plain http works when the URL itself is http.

static bool is_https(const char *url)
{
    return strncasecmp(url, "https://", 8) == 0;
}

static void log_heap(const char *when)
{
    ESP_LOGI(TAG, "%s: %u bytes free, largest block %u, lowest ever %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} body_t;

static esp_err_t on_http(esp_http_client_event_t *ev)
{
    body_t *b = ev->user_data;
    if (!b) {
        return ESP_OK;
    }
    if (ev->event_id == HTTP_EVENT_HEADERS_SENT) {
        // A new request, such as the next hop of a redirect: only the last
        // answer's body counts.
        b->len = 0;
    } else if (ev->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(ev->client) == 200) {
        size_t need = b->len + ev->data_len + 1;
        if (need > CHECK_MAX_BODY) {
            return ESP_FAIL;
        }
        if (need > b->cap) {
            size_t cap = b->cap ? b->cap : 2048;
            while (cap < need) {
                cap *= 2;
            }
            cap = cap > CHECK_MAX_BODY ? CHECK_MAX_BODY : cap;
            char *nb = realloc(b->buf, cap);
            if (!nb) {
                return ESP_FAIL;
            }
            b->buf = nb;
            b->cap = cap;
        }
        memcpy(b->buf + b->len, ev->data, ev->data_len);
        b->len += ev->data_len;
        b->buf[b->len] = '\0';
    }
    return ESP_OK;
}

static void add_note(const char *line, void *ctx)
{
    cJSON_AddItemToArray((cJSON *)ctx, cJSON_CreateString(line));
}

esp_err_t lsb_ota_check(cJSON **result)
{
    *result = NULL;
    if (!lsb_net_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    const char *url = CONFIG_LSB_OTA_URL;
    body_t b = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_http,
        .user_data = &b,
        .timeout_ms = 10000,
        .buffer_size = 2048,
        .max_redirection_count = 4,
        .user_agent = USER_AGENT,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    log_heap("Release check");
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        ESP_LOGW(TAG, "Release check failed: no memory");
        return ESP_ERR_NO_MEM;
    }
    esp_http_client_set_header(c, "Accept", "application/json, */*;q=0.5");
    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    log_heap("Release check done");
    if (err != ESP_OK || status != 200 || !b.len) {
        ESP_LOGW(TAG, "Release check failed: %s, HTTP %d", esp_err_to_name(err), status);
        free(b.buf);
        return ESP_FAIL;
    }
    cJSON *rel = cJSON_Parse(b.buf);
    free(b.buf);
    if (!rel) {
        ESP_LOGW(TAG, "Release check: unreadable answer");
        return ESP_FAIL;
    }
    strlcpy(s.latest, otar_tag_version(lsb_json_str(rel, "tag_name", "")), sizeof(s.latest));
    // The whole name must match: the installer's parts start with the same name.
    char want[96];
    bool named = otar_asset_name(want, sizeof(want), s.latest, lsb_ota_build_name());
    s.asset_url[0] = '\0';
    s.asset_size = 0;
    const cJSON *a;
    cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(rel, "assets"))
    {
        const char *img = lsb_json_str(a, "browser_download_url", "");
        // An image comes over https, or over http only when the release
        // URL itself is http.
        bool scheme_ok = is_https(img) || (!is_https(url) && strncasecmp(img, "http://", 7) == 0);
        if (named && strcmp(lsb_json_str(a, "name", ""), want) == 0 && scheme_ok && strlen(img) < sizeof(s.asset_url)) {
            strlcpy(s.asset_url, img, sizeof(s.asset_url));
            double size = lsb_json_num(a, "size", 0);
            s.asset_size = size > 0 && size < 16 * 1024 * 1024 ? (size_t)size : 0;
        }
    }
    bool newer = otar_version_compare(s.latest, lsb_ota_version()) > 0;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "latest", s.latest);
    cJSON_AddBoolToObject(o, "available", newer && s.asset_url[0]);
    cJSON *notes = cJSON_AddArrayToObject(o, "notes");
    otar_bullets(lsb_json_str(rel, "body", ""), 12, 200, add_note, notes);
    cJSON_Delete(rel);
    ESP_LOGI(TAG, "Latest release %s%s%s", s.latest, newer ? ", newer than this version" : "",
             newer && !s.asset_url[0] ? ", but it has no file for this build" : "");
    *result = o;
    return ESP_OK;
}

// arg: the image's URL, the task's own copy (a release check meanwhile
// rewrites s.asset_url).
static void download_task(void *arg)
{
    char *url = arg;
    esp_http_client_config_t http = {
        .url = url,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .keep_alive_enable = true,
        .max_redirection_count = 4,
        .user_agent = USER_AGENT,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t h = NULL;
    const char *fail = "download_failed";
    log_heap("Download");
    esp_err_t err = esp_https_ota_begin(&cfg, &h);
    if (err == ESP_OK) {
        esp_app_desc_t d;
        if (esp_https_ota_get_img_desc(h, &d) != ESP_OK || strcmp(d.project_name, "lampsmartbridge32") != 0) {
            err = ESP_FAIL;
            fail = "not_firmware";
        } else if (otar_version_compare(d.version, lsb_ota_version()) <= 0) {
            // An older image offered as an update is refused, so a server
            // can't push a bridge back. An uploaded file can.
            ESP_LOGW(TAG, "Downloaded image %s is not newer than %s", d.version, lsb_ota_version());
            err = ESP_FAIL;
            fail = "not_newer";
        } else {
            strlcpy(s.version, d.version, sizeof(s.version));
            notify();
        }
    }
    while (err == ESP_OK) {
        err = esp_https_ota_perform(h);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }
        err = ESP_OK;
        // A server sending the image in chunks gives no length (-1); the
        // size release.json lists stands in for it.
        int len = esp_https_ota_get_image_size(h);
        set_pct((size_t)esp_https_ota_get_image_len_read(h), len > 0 ? (size_t)len : s.asset_size);
    }
    if (err == ESP_OK && !esp_https_ota_is_complete_data_received(h)) {
        err = ESP_FAIL;
    }
    size_t total = h ? (size_t)esp_https_ota_get_image_len_read(h) : 0;
    if (err == ESP_OK) {
        set_phase(LSB_OTA_VERIFY, NULL);
        err = esp_https_ota_finish(h);
        h = NULL;
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            fail = refusal(total);
        }
    } else if (h) {
        esp_https_ota_abort(h);
    }
    log_heap("Download done");
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Version %s downloaded and its signature checked; restarting", s.version);
        lsb_sys_set_restart_reason("update");
        restart_soon();
    } else {
        ESP_LOGW(TAG, "Install failed: %s (%s)", fail, esp_err_to_name(err));
        set_phase(LSB_OTA_REJECTED, fail);
        s.busy = false;
    }
    free(url);
    vTaskDelete(NULL);
}

esp_err_t lsb_ota_install_latest(void)
{
    if (s.busy) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s.asset_url[0] || otar_version_compare(s.latest, lsb_ota_version()) <= 0) {
        cJSON *r = NULL;
        esp_err_t err = lsb_ota_check(&r);
        cJSON_Delete(r);
        if (err != ESP_OK || !s.asset_url[0]) {
            return ESP_ERR_NOT_FOUND;
        }
    }
    s.busy = true;
    s.pct = s.asset_size ? 0 : -1;
    strlcpy(s.version, s.latest, sizeof(s.version));
    set_phase(LSB_OTA_DOWNLOAD, NULL);
    ESP_LOGI(TAG, "Downloading version %s", s.latest);
    char *url = strdup(s.asset_url);
    if (!url || xTaskCreate(download_task, "lsb_ota_dl", 8192, url, 4, NULL) != pdPASS) {
        free(url);
        s.busy = false;
        set_phase(LSB_OTA_IDLE, NULL);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
