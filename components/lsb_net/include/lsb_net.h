// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_net: Wi-Fi in AP+STA mode, the setup hotspot and its captive DNS,
// scanning, joining with the failure classified, mDNS, SNTP, and Improv
// Wi-Fi on the serial port.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LSB_WIFI_IDLE = 0,
    LSB_WIFI_JOINING,   // associating and checking the password
    LSB_WIFI_DHCP,      // associated, waiting for an address
    LSB_WIFI_JOINED,
    LSB_WIFI_FAILED,
} lsb_wifi_phase_t;

typedef enum {
    LSB_WIFI_ERR_NONE = 0,
    LSB_WIFI_ERR_WRONG_PASSWORD,
    LSB_WIFI_ERR_NOT_FOUND,
    LSB_WIFI_ERR_NO_IP,
} lsb_wifi_error_t;

const char *lsb_wifi_phase_name(lsb_wifi_phase_t p); // "idle", "joining", ...
const char *lsb_wifi_error_name(lsb_wifi_error_t e); // NULL for none, "wrong_password", ...

// Bring up the network interfaces and the Wi-Fi driver, and work out the
// bridge ID from the base MAC.
esp_err_t lsb_net_init(void);

// Join the saved network, or start the setup hotspot when there is none.
// While setup is not finished the hotspot stays up as well.
esp_err_t lsb_net_start(bool setup_done);

// Names. The bridge ID is the last 4 hex digits of the base (station) MAC.
const char *lsb_net_bridge_id(void);       // "7F3A"
const char *lsb_net_hotspot_ssid(void);    // "LampSmartBridge32-7F3A"
const char *lsb_net_display_name(void);    // "LampSmartBridge32 7F3A"
void lsb_net_hostname(char *out, size_t len); // the name mDNS really got, with ".local"
void lsb_net_base_mac(uint8_t mac[6]);

// Scanning (on the hotspot during setup).
esp_err_t lsb_net_scan_start(void);
cJSON *lsb_net_scan_json(void);            // {"scanning", "networks": [...]}

// Join a network. Asynchronous: follow lsb_net_phase(). The network is
// saved once the bridge has an address.
esp_err_t lsb_net_join(const char *ssid, const char *password);
lsb_wifi_phase_t lsb_net_phase(void);
lsb_wifi_error_t lsb_net_error(void);
const char *lsb_net_join_ssid(void);       // the network being joined or joined
bool lsb_net_current_ssid(char *out, size_t len); // the network the station is on now

bool lsb_net_connected(void);              // station has an address
bool lsb_net_sta_ip(char *out, size_t len);
int lsb_net_rssi(void);                    // 0 when not connected
const char *lsb_net_rssi_level(int rssi);  // "excellent", "good", "fair", "weak"
bool lsb_net_saved_ssid(char *out, size_t len);

// The network group of Bridge information (http-api.md, /api/bridge).
cJSON *lsb_net_info_json(void);

// The bridge's name and IPv4 settings (http-api.md#network).
cJSON *lsb_net_network_json(void);
// NULL: the default, lampsmartbridge32-xxxx. ESP_ERR_INVALID_ARG for a bad name.
esp_err_t lsb_net_set_hostname(const char *name);
bool lsb_net_hostname_valid(const char *name);
// {"mode": "dhcp"} or {"mode": "static", "ip", "netmask", "gateway", "dns"}.
// Saved for the current network and applied about a second later.
// ESP_ERR_INVALID_ARG for addresses that don't make a subnet.
esp_err_t lsb_net_set_ipv4(const cJSON *ipv4);
// Back to DHCP (the button hold).
void lsb_net_reset_ipv4(void);
// Change Network after setup: turn the hotspot on and join `ssid`; the saved
// network stays saved until the new one has an address.
esp_err_t lsb_net_change(const char *ssid, const char *password);

// The setup hotspot.
bool lsb_net_hotspot_on(void);
void lsb_net_hotspot_stop_after(uint32_t seconds);
int lsb_net_hotspot_off_in(void);          // seconds until it turns off, -1 when not scheduled
// Whether an IPv4 address (network byte order) belongs to a hotspot client.
bool lsb_net_is_hotspot_client(uint32_t addr);

// Time: SNTP once joined; the browser's clock until then.
bool lsb_net_time_synced(void);
void lsb_net_set_time(int64_t epoch);
void lsb_net_set_tz_offset(int minutes_east); // applied to log times and "errors today"
int lsb_net_tz_offset_now(void);              // the current UTC offset in minutes east
// The time zone (http-api.md#time-zone), kept in the "ui" document.
cJSON *lsb_net_timezone_json(void);
// From the settings page: `automatic`, or a zone `name` and its POSIX `rule`.
esp_err_t lsb_net_set_timezone(bool automatic, const char *name, const char *rule);
// From the browser (PUT /api/time): taken only while the time zone is
// automatic. `rule` and `name` may be NULL (an offset alone).
void lsb_net_browser_timezone(int offset_min, const char *name, const char *rule);

// Something changed (phase, connection, hotspot). Called from the event task.
typedef void (*lsb_net_listener_t)(void *ctx);
void lsb_net_add_listener(lsb_net_listener_t cb, void *ctx);

// Setup has finished: the hotspot now only returns when the network is lost.
void lsb_net_setup_done(void);

// mDNS. Something else that names the responder's host calls
// lsb_net_mdns_refresh() afterwards to put the bridge's name back, or
// lsb_net_mdns_delegate() to have the bridge's name answered as an extra
// (delegated) host name with the bridge's address.
void lsb_net_mdns_refresh(void);
void lsb_net_mdns_delegate(void);

// Improv Wi-Fi over the serial console.
void lsb_net_improv_start(const char *firmware_name, const char *firmware_version, const char *chip);

#ifdef __cplusplus
}
#endif
