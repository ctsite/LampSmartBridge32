// SPDX-License-Identifier: GPL-3.0-or-later
//
// Firmware updates by upload (docs/http-api.md#firmware). A new image is
// written to the other OTA slot and runs on trial: unless it reaches
// Wi-Fi and starts Bluetooth within five minutes, the bootloader goes
// back to the previous one.

#include "lsb_ota.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lsb_ble.h"
#include "lsb_net.h"
#include "lsb_settings.h"
#include "sdkconfig.h"

static const char *TAG = "ota";

#define SELF_TEST_MS (5 * 60 * 1000)
#define SELF_TEST_STACK 4096
#define HEADER_BYTES (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))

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
        return reject(err, err_len, "wrong_chip", detail);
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
        return reject(err, err_len, "not_firmware", NULL);
    }
    ESP_LOGI(TAG, "Image checked; restarting into %s", s.version);
    lsb_sys_set_restart_reason("update");
    restart_soon();
    return ESP_OK;
}

