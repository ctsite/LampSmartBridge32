// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings documents in NVS. Each document is one blob of JSON text in the
// "kb" namespace. NVS writes a new blob completely before it drops the old
// one, so a power cut during a save leaves the previous document intact.

#include "lsb_settings.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

#define NS_SETTINGS "kb"
#define NS_SYS "lsb_sys"
#define MAX_DOC (32 * 1024)

static const char *TAG = "boot";
static SemaphoreHandle_t s_lock;
static uint32_t s_boot_count;
static char s_recorded_reason[24];

static char *read_text(const char *key, size_t *out_len)
{
    nvs_handle_t h;
    if (nvs_open(NS_SETTINGS, NVS_READONLY, &h) != ESP_OK) {
        return NULL;
    }
    size_t len = 0;
    char *text = NULL;
    if (nvs_get_blob(h, key, NULL, &len) == ESP_OK && len > 0 && len <= MAX_DOC) {
        text = malloc(len + 1);
        if (text && nvs_get_blob(h, key, text, &len) == ESP_OK) {
            text[len] = '\0';
            if (out_len) {
                *out_len = len;
            }
        } else {
            free(text);
            text = NULL;
        }
    }
    nvs_close(h);
    return text;
}

static esp_err_t write_text(const char *key, const char *text, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_SETTINGS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, key, text, len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void sys_init(void)
{
    nvs_handle_t h;
    if (nvs_open(NS_SYS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    uint32_t boots = 0;
    nvs_get_u32(h, "boots", &boots);
    s_boot_count = boots + 1;
    nvs_set_u32(h, "boots", s_boot_count);
    size_t len = sizeof(s_recorded_reason);
    if (nvs_get_str(h, "reason", s_recorded_reason, &len) != ESP_OK) {
        s_recorded_reason[0] = '\0';
    }
    nvs_erase_key(h, "reason");
    nvs_commit(h);
    nvs_close(h);
}

esp_err_t lsb_settings_init(void)
{
    s_lock = xSemaphoreCreateRecursiveMutex();
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES) {
        // The partition is full of stale pages: the only way to boot is to
        // erase it. Settings are lost; say so loudly.
        ESP_LOGE(TAG, "NVS is full and was erased; settings are lost");
        nvs_flash_erase();
        err = nvs_flash_init();
    } else if (err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // Written by a newer ESP-IDF. Never erase it: a later version that
        // understands it may still run. Run without settings until then.
        ESP_LOGE(TAG, "NVS was written by a newer ESP-IDF; settings are not readable by this version");
        return err;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return err;
    }
    sys_init();
    return ESP_OK;
}

cJSON *lsb_settings_load(const char *key)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    char *text = read_text(key, NULL);
    xSemaphoreGiveRecursive(s_lock);
    if (!text) {
        return NULL;
    }
    cJSON *doc = cJSON_Parse(text);
    if (!doc) {
        ESP_LOGW(TAG, "Settings document %s is not valid JSON; keeping it as is", key);
    }
    free(text);
    return doc;
}

cJSON *lsb_settings_load_obj(const char *key)
{
    if (!lsb_settings_exists(key)) {
        return cJSON_CreateObject();
    }
    cJSON *doc = lsb_settings_load(key);
    if (doc && !cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }
    return doc;
}

esp_err_t lsb_settings_save(const char *key, const cJSON *doc)
{
    if (!lsb_settings_key_valid(key) || !doc) {
        return ESP_ERR_INVALID_ARG;
    }
    char *text = cJSON_PrintUnformatted(doc);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t err = write_text(key, text, strlen(text));
    xSemaphoreGiveRecursive(s_lock);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Saving settings document %s failed: %s", key, esp_err_to_name(err));
    }
    free(text);
    return err;
}

esp_err_t lsb_settings_erase(const char *key)
{
    nvs_handle_t h;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t err = nvs_open(NS_SETTINGS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_key(h, key);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGiveRecursive(s_lock);
    return err;
}

esp_err_t lsb_settings_erase_all(void)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    return nvs_flash_erase();
}

bool lsb_settings_exists(const char *key)
{
    nvs_handle_t h;
    if (nvs_open(NS_SETTINGS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    bool found = nvs_get_blob(h, key, NULL, &len) == ESP_OK;
    nvs_close(h);
    return found;
}

void lsb_settings_foreach(const char *prefix, lsb_settings_key_cb cb, void *ctx)
{
    // Collect first: the callback may save documents, which would disturb
    // a running iterator.
    char (*keys)[16] = calloc(128, 16);
    if (!keys) {
        return;
    }
    int n = 0;
    size_t plen = prefix ? strlen(prefix) : 0;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    nvs_iterator_t it = NULL;
    esp_err_t res = nvs_entry_find(NVS_DEFAULT_PART_NAME, NS_SETTINGS, NVS_TYPE_BLOB, &it);
    while (res == ESP_OK && n < 128) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (strncmp(info.key, prefix ? prefix : "", plen) == 0) {
            strlcpy(keys[n++], info.key, 16);
        }
        res = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    xSemaphoreGiveRecursive(s_lock);
    for (int i = 0; i < n; i++) {
        cb(keys[i], ctx);
    }
    free(keys);
}

bool lsb_settings_get_str(const char *key, const char *field, char *out, size_t len)
{
    cJSON *doc = lsb_settings_load(key);
    const char *v = lsb_json_str(doc, field, NULL);
    if (v) {
        strlcpy(out, v, len);
    }
    cJSON_Delete(doc);
    return v != NULL;
}

esp_err_t lsb_settings_set_str(const char *key, const char *field, const char *value)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    cJSON *doc = lsb_settings_load_obj(key);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (doc) {
        lsb_json_set_str(doc, field, value);
        err = lsb_settings_save(key, doc);
        cJSON_Delete(doc);
    }
    xSemaphoreGiveRecursive(s_lock);
    return err;
}

// ---- System records ----------------------------------------------------

uint32_t lsb_sys_boot_count(void)
{
    return s_boot_count;
}

void lsb_sys_set_restart_reason(const char *reason)
{
    lsb_sys_set_str("reason", reason);
}

const char *lsb_sys_recorded_restart_reason(void)
{
    return s_recorded_reason;
}

const char *lsb_sys_restart_reason(void)
{
    if (s_recorded_reason[0]) {
        return s_recorded_reason;
    }
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
        return "power_on";
    case ESP_RST_EXT:
        return "reset_button";
    case ESP_RST_SW:
        return "restart";
    case ESP_RST_PANIC:
        return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return "watchdog";
    case ESP_RST_BROWNOUT:
        return "brownout";
    default:
        return "unknown";
    }
}

esp_err_t lsb_sys_set_str(const char *key, const char *value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_SYS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = value ? nvs_set_str(h, key, value) : nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

bool lsb_sys_get_str(const char *key, char *out, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(NS_SYS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_get_str(h, key, out, &len) == ESP_OK;
    nvs_close(h);
    return ok;
}

// ---- Factory data ("fctry" partition) -------------------------------------
// The HomeKit setup code. Never part of settings or resets.

#define FCTRY_PART "fctry"
#define NS_FCTRY "lsb_fctry"

static bool fctry_ready(void)
{
    static bool ready;
    if (!ready) {
        esp_err_t err = nvs_flash_init_partition(FCTRY_PART);
        if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            nvs_flash_erase_partition(FCTRY_PART);
            err = nvs_flash_init_partition(FCTRY_PART);
        }
        ready = err == ESP_OK;
    }
    return ready;
}

bool lsb_fctry_get_str(const char *key, char *out, size_t len)
{
    nvs_handle_t h;
    if (!fctry_ready() || nvs_open_from_partition(FCTRY_PART, NS_FCTRY, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_get_str(h, key, out, &len) == ESP_OK;
    nvs_close(h);
    return ok;
}

esp_err_t lsb_fctry_set_str(const char *key, const char *value)
{
    nvs_handle_t h;
    if (!fctry_ready()) {
        return ESP_ERR_NVS_NOT_INITIALIZED;
    }
    esp_err_t err = nvs_open_from_partition(FCTRY_PART, NS_FCTRY, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
