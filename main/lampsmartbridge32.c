// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boot sequence: settings and logs first, then the network, the lamps
// (which bring up Bluetooth), the web UI and MQTT.

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lsb_button.h"
#include "lsb_homekit.h"
#include "lsb_lamp.h"
#include "lsb_log.h"
#include "lsb_mqtt.h"
#include "lsb_net.h"
#include "lsb_ota.h"
#include "lsb_settings.h"
#include "lsb_web.h"
#include "sdkconfig.h"

static const char *TAG = "boot";

// Allocations that fail are counted where they happen and reported from
// a timer: logging inside the allocator could itself need memory.
#define MEM_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
static volatile uint32_t s_fail_count, s_fail_size;
static const char *volatile s_fail_where;
static uint32_t s_fail_reported;

static void on_alloc_failed(size_t size, uint32_t caps, const char *fn)
{
    (void)caps;
    s_fail_count++;
    s_fail_size = size;
    s_fail_where = fn;
}

static void report_memory(void *arg)
{
    (void)arg;
    uint32_t n = s_fail_count;
    if (n != s_fail_reported) {
        ESP_LOGW(TAG, "Out of memory: %u allocations failed, the last of %u bytes in %s; %u bytes free, largest block %u",
                 (unsigned)(n - s_fail_reported), (unsigned)s_fail_size, s_fail_where ? s_fail_where : "?",
                 (unsigned)heap_caps_get_free_size(MEM_CAPS), (unsigned)heap_caps_get_largest_free_block(MEM_CAPS));
        s_fail_reported = n;
    }
}

static bool setup_done(void)
{
    cJSON *setup = lsb_settings_load_obj("setup");
    bool done = setup && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(setup, "done"));
    cJSON_Delete(setup);
    return done;
}

// The button hold cleared the admin password: the sessions it guarded
// end, and a static address that can't be reached gives way to DHCP.
static void on_button_reset(void)
{
    lsb_web_end_sessions();
    lsb_net_reset_ipv4();
}

void app_main(void)
{
    heap_caps_register_failed_alloc_callback(on_alloc_failed);
    lsb_log_init();
    // Without readable settings the bridge still starts, as a new one, so
    // the web UI and serial flashing stay reachable.
    if (lsb_settings_init() != ESP_OK) {
        ESP_LOGE(TAG, "Starting without stored settings");
    }
    ESP_LOGI(TAG, "LampSmartBridge32 %s on %s, start %u, restart reason %s", lsb_ota_version(), lsb_ota_chip_name(),
             (unsigned)lsb_sys_boot_count(), lsb_sys_restart_reason());
    lsb_ota_boot();

    ESP_ERROR_CHECK(lsb_net_init());
    bool done = setup_done();
    ESP_ERROR_CHECK(lsb_net_start(done));
    lsb_net_improv_start(CONFIG_LSB_FIRMWARE_NAME, lsb_ota_version(), lsb_ota_chip_name());
    if (lsb_lamp_start() != ESP_OK) {
        ESP_LOGE(TAG, "The lamps didn't start: Bluetooth is off");
    }
    ESP_ERROR_CHECK(lsb_web_start());
    lsb_mqtt_start();
    lsb_homekit_boot();
    lsb_button_start(on_button_reset);
    lsb_ota_self_test_start();
    ESP_LOGI(TAG, "Started; setup %s; %u bytes free, largest block %u", done ? "finished" : "not finished",
             (unsigned)heap_caps_get_free_size(MEM_CAPS), (unsigned)heap_caps_get_largest_free_block(MEM_CAPS));
    const esp_timer_create_args_t t = {.callback = report_memory, .name = "lsb_mem"};
    esp_timer_handle_t timer;
    if (esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, 10 * 1000 * 1000);
    }
}
