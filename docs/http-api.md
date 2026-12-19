# HTTP API

The page (`web/`) and the firmware (`components/lsb_web`) talk through this API. `tools/mock_server.py` implements all of it, so the page can be worked on without a board.

## Conventions

- Every request other than `GET` carries the header `X-LampSmart: 1`, `403 {"error": "csrf"}` otherwise: a page on another site can't set it without the browser asking first.
- JSON bodies and replies, UTF-8. Errors are `{"error": "<code>"}` with the status given below; `400 {"error": "bad_request"}` for a malformed body or a value out of range, everywhere.
- **Sessions.** `POST /api/login` sets the cookie `lsb_session` (`HttpOnly`, `SameSite=Strict`, `Path=/`). Every endpoint not marked *open* needs a session, `401 {"error": "login_required"}` otherwise. A bridge whose admin password was declined needs none.
- **Setup mode** lasts from the first start (or an erase) until `POST /api/setup/finish`. On the hotspot (`192.168.4.0/24`) only the *open* endpoints and the Wi-Fi ones answer while in setup mode; the rest give `403 {"error": "home_network_only"}`.
- No WebSocket: the page polls (`/api/lamps` every 2 s while a lamp screen is open, `/api/logs?since=` every 2 s on Logs, `/api/listen` and `/api/pairing` every second while those run).
- Lamp brightness is 1–100 (%), colour temperature is in kelvin (`ct_k`), clamped to the lamp's `ct_min_k`…`ct_max_k`.

## Common

| Method | Path | |
|---|---|---|
| `GET` | `/api/info` | *Open.* `{"product": "LampSmartBridge32", "version", "bridge_id": "7F3A", "hostname": "lampsmartbridge32-7f3a", "mode": "setup" \| "normal", "admin": "unset" \| "set" \| "declined", "session": bool, "via": "hotspot" \| "home", "lang": "<code>" \| null, "families": [{"id": "lampsmart", "codecs": ["lampsmart_v3", …]}, …], "codecs": ["lampsmart_v3", …], "scenes": [{"id": "bright", "name": "Bright", "brightness": 100, "ct_pct": 50}, …]}`. `codecs` lists the encodable codecs; `families` the pairing groups in the order the page offers them: `lampsmart` (LampSmart Pro, which 智光PRO sends), `zhiguang`, `zhijia`, `zhimei`; `scenes` the built-in scenes (below) |
| `GET` | `/api/reach` | *Open.* `{"via": "hotspot" \| "home"}`, with `Access-Control-Allow-Origin: *` |
| `GET` / `PUT` | `/api/lang` | `{"lang": "<code>" \| null}`; `GET` is *open*, `PUT` needs a session after setup. Any tag of at most 15 characters is stored |

## Setup

| Method | Path | |
|---|---|---|
| `POST` | `/api/wifi/scan` | *Open during setup.* Start a scan, `202` |
| `GET` | `/api/wifi/scan` | *Open during setup.* `{"scanning": bool, "networks": [{"ssid", "rssi", "level": 1-3, "secure": bool}]}`, strongest first, one per SSID |
| `POST` | `/api/wifi/connect` | *Open during setup.* `{"ssid", "password"}` → `202` |
| `GET` | `/api/wifi/status` | *Open during setup.* `{"phase": "idle" \| "joining" \| "joined" \| "failed", "error": "wrong_password" \| "not_found" \| "no_ip" \| null, "ssid", "ip", "hostname"}` |
| `POST` | `/api/setup/finish` | Ends setup mode; the hotspot turns off 5 minutes later. `409 {"error": "no_password"}` while the admin password is `unset` |

After setup the Wi-Fi endpoints need a session (to move the bridge to another network from Bridge information).

## Admin

| Method | Path | |
|---|---|---|
| `POST` | `/api/admin/password` | `{"password"}`, at least 8 characters, while none is set (`409 {"error": "password_set"}`); also logs in. Home network only (`403 home_network_only`) |
| `DELETE` | `/api/admin/password` | `{"password"}` → remove it (then `admin` is `declined`). `403 {"error": "wrong_password"}` |
| `POST` | `/api/admin/decline` | Go without a password, while none is set. Home network only |
| `POST` | `/api/login` | *Open.* `{"password"}` → cookie. `403 {"error": "wrong_password"}`; after 5 wrong tries `429 {"error": "too_many_attempts", "retry_s"}` |
| `POST` | `/api/logout` | *Open.* Ends the session |

Holding the board's BOOT button for 10 s clears the admin password (`admin` becomes `unset`).

## Lamps

A lamp:

```json
{"uid": "l3", "name": "Living room", "codec": "zhiguang_v2", "id": 51234, "index": 1,
 "ct_min_k": 2700, "ct_max_k": 6500, "tx_ms": 600, "topic": "living_room",
 "follow": [{"codec": "zhiguang_v2", "id": 9123456, "index": 1}],
 "state": {"on": true, "brightness": 80, "ct_k": 4000, "night": false, "scene": null,
           "source": "bridge", "age_s": 12}}
```

`uid` is fixed when the lamp is added and never reused. `id` is the paired ID (decimal; the page shows it in hex). `topic` is the lamp's MQTT topic part. `follow` lists other senders that control this lamp, at most 4: the app and the remote each have an ID of their own, which differs from the bridge's when the bridge paired as a new remote. A heard command from the lamp's own codec + ID + index, or from one in `follow`, updates the lamp's state. `state` is the **assumed state**: what the bridge last sent, or last heard the app or a remote send to this lamp. `source` is `"bridge"`, `"app"`, `"remote"` or `null` (nothing known since the lamp was added); `age_s` is how long ago it was set, `null` with no source. `scene` names the scene the state is in (on, not night, and the scene's brightness and colour temperature exactly), else `null`.

| Method | Path | |
|---|---|---|
| `GET` | `/api/lamps` | `{"lamps": [lamp], "max": 16}` |
| `POST` | `/api/lamps` | `{"name", "codec", "id", "index"}`, `id` and `index` optional (a new random ID and index 1) → `201` lamp. `400 {"error": "bad_codec"}`; `409 {"error": "lamp_limit"}` |
| `PUT` | `/api/lamps/{uid}` | `{"name", "codec", "id", "index", "ct_min_k", "ct_max_k", "tx_ms", "follow"}`, any subset → lamp. `ct_min_k` 1500–9000 < `ct_max_k`; `tx_ms` 200–3000; `follow` replaces the whole list (`codec` may be any decodable codec, remotes included) |
| `POST` | `/api/lamps/{uid}/follow` | `{"codec", "id", "index"}` → lamp: add one sender to `follow` (from the Listen view: "This controls …"). Already there: unchanged. `409 {"error": "follow_limit"}` |
| `DELETE` | `/api/lamps/{uid}` | Remove it (the lamp keeps its pairing) |
| `POST` | `/api/lamps/{uid}/command` | `{"on": bool, "brightness": 1-100, "ct_k": int, "night": true}`, any subset, or `{"scene": "<id>"}` alone → `202` lamp with the new assumed state. `409 {"error": "unsupported"}` when the codec has no such command. Commands are queued and sent one after another; a newer brightness or colour temperature for the same lamp replaces one still waiting. LampSmart Pro codecs have no brightness or colour temperature command: the bridge sends both together as cold and warm levels, as ha-ble-adv does (both channels full at the middle of the lamp's range) |
| `POST` | `/api/lamps/{uid}/pair` | Send Pair with the lamp's codec and ID → `202`. The person power-cycles the lamp first |
| `POST` | `/api/lamps/{uid}/unpair` | Send Unpair → `202` |
| `POST` | `/api/lamps/{uid}/blink` | Off, then on 1.5 s later, to find which lamp it is → `202` |

### Scenes

Built into the firmware (`lsb_lamp.c`), the same for the page and MQTT. A scene turns the lamp on and sets its brightness and colour temperature, as far as its codec has them. The colour temperature is a place in the lamp's own range (`ct_pct`, 0 warmest, 100 coldest), rounded to 50 K: on a LampSmart Pro lamp both channels are fully lit only in the middle, so `bright` is its brightest.

| `id` | MQTT name | Brightness | `ct_pct` | At 2700–6500 K |
|---|---|---|---|---|
| `bright` | `Bright` | 100 | 50 | 4600 K |
| `reading` | `Reading` | 100 | 80 | 5750 K |
| `daylight` | `Daylight` | 100 | 100 | 6500 K |
| `cozy` | `Cozy` | 50 | 10 | 3100 K |
| `movie` | `Movie` | 15 | 20 | 3450 K |

## Pairing a new lamp

The bridge pairs as one more remote with an ID of its own. Which codec the lamp takes isn't known in advance, so the bridge sends Pair in every codec of the chosen app family, one after another, and then the person tests them one by one.

| Method | Path | |
|---|---|---|
| `POST` | `/api/pairing` | `{"family": "lampsmart"}` (or `"all"`, every encodable codec) → `202 {"id", "index": 1, "codecs": [...], "seconds": 12}`: a new random ID that every codec of the family carries whole, then Pair in each codec of the family in turn, round after round, for `seconds`. Sending for a while means the person can switch the lamp on before or after tapping Pair. `400 {"error": "bad_family"}`, `409 {"error": "busy"}` while a pairing runs |
| `GET` | `/api/pairing` | `{"phase": "idle" \| "sending" \| "sent", "family", "id", "index", "codecs", "remaining_s", "rounds": n}` |
| `POST` | `/api/pairing/test` | `{"codec"}`: blink with that codec and the pairing's ID (off, on 1.5 s later) → `202`. `409 {"error": "no_pairing"}` without a pairing in progress |
| `POST` | `/api/pairing/finish` | `{"codec", "name"}` → `201` lamp, with the pairing's ID and index; ends the pairing |
| `DELETE` | `/api/pairing` | Abandon it |

## Listening

The bridge listens for the app and the remote. A heard command whose codec, ID and index match a lamp updates that lamp's state, at all times. Listen mode also collects what it hears, so a lamp can be added with the app's own ID (no pairing) or a failed pairing can be diagnosed.

| Method | Path | |
|---|---|---|
| `POST` | `/api/listen` | `{"seconds": 10-300}` → `202`; clears the last results |
| `GET` | `/api/listen` | `{"running": bool, "remaining_s", "heard": [heard], "raw": [raw]}` |
| `DELETE` | `/api/listen` | Stop |

`heard` (decoded), newest first, one entry per codec + ID + index: `{"codec", "encodable": bool, "id", "index", "last_op": "on" \| "off" \| "brightness" \| "ct" \| "cold_warm" \| "night" \| "pair" \| "unpair" \| "other", "cmd": 165, "count", "rssi", "age_s", "lamp_uid": "l3" \| null}`. `lamp_uid` names the lamp it controls (its own ID or a `follow` entry). An entry with `encodable: false` (a remote) can only be followed, not added as a lamp.

`raw`, the loudest adverts that didn't decode (at most 20, louder than −70 dBm), one per distinct payload: `{"addr", "rssi", "count", "age_s", "data": "<hex>"}`.

## Bridge

| Method | Path | |
|---|---|---|
| `GET` | `/api/bridge` | `{"version", "idf", "build_time", "chip": "ESP32", "cores", "flash_mb", "psram": false, "heap_free", "heap_min", "uptime_s", "reset_reason", "wifi": {"ssid", "rssi", "channel", "ip", "mac", "hostname"}, "mqtt": {"state", "error"}, "ble": {"sent", "heard", "decoded"}, "homekit": {"enabled", "running", "paired", "controllers", "error"}, "lamps": n}` |
| `PUT` | `/api/network` | `{"hostname"}`: 1–32 of `a-z0-9-`, `null` for the default; `400 {"error": "bad_hostname"}` |
| `GET` | `/api/logs` | `?since=<seq>` → `{"lines": [{"seq", "t": "HH:MM:SS", "lv": "I" \| "W" \| "E", "tag", "msg"}]}`, oldest first, newer than `since` |
| `POST` | `/api/restart` | `202`, restarts about 1 s later |
| `POST` | `/api/factory-reset` | `{"bridge_id", "password"}` → `202`, erases every setting, HomeKit pairings included, and restarts. The HomeKit setup code stays (it lives in the `fctry` partition). `400 {"error": "bad_confirm"}`, `403 {"error": "wrong_password"}` |

Log tags: `boot wifi http mqtt ble lamp ota hap`.

## MQTT

| Method | Path | |
|---|---|---|
| `GET` | `/api/mqtt` | `{"enabled", "host", "port", "user", "password": {"set": bool}, "topic", "topic_default", "telemetry_s", "ha_discovery", "state": "off" \| "connecting" \| "connected" \| "error", "error": "unreachable" \| "dns" \| "auth" \| "refused" \| null}` |
| `PUT` | `/api/mqtt` | Same fields, any subset; `password` a string to change it, `null` to clear it, absent to keep it → `202`. `400`: `bad_host` (empty while enabled), `bad_port`, `bad_topic` (1–32 of letters, digits, `-`, `_`) |

## HomeKit

Off until turned on, in setup (the step after the first lamp, so the lamps are there when the Home app pairs) or in the settings. While it is off HomeKit is never set up: no HAP server, no `_hap._tcp` record, none of its memory. It can't be taken down once running, so turning it off restarts the bridge. Each lamp is a Lightbulb with On, Brightness and Color Temperature (within the lamp's range), showing the assumed state; HAP listens on port 51827.

| Method | Path | |
|---|---|---|
| `GET` | `/api/homekit` | `{"enabled", "running", "error": "no_memory" \| "failed" \| null, "code": "123-45-678", "setup_uri": "X-HM://…", "qr": {"size", "modules"}, "paired": bool, "controllers": n}`. `error` only while enabled but not running. `code`, `setup_uri` and `qr` only while running. Asking while running with no controller reopens pairing if HomeKit closed it (10 minutes after it starts) |
| `PUT` | `/api/homekit` | `{"enabled": bool}`. `true`: stored, HomeKit starts now; `200` with the `GET` object, whose `error` says why if it didn't start (the setting stays and is tried at every start). `false`: stored; `202 {"restart": true}` and a restart about 1.5 s later when HomeKit was running, else `200` with the `GET` object |
| `DELETE` | `/api/homekit/pairings` | Forget every controller and the bridge's HomeKit identity: `200 {"removed": n, "restart": true}`, and HomeKit restarts the bridge about a second later. `409 {"error": "not_running"}` |

`qr.modules` is the QR code's module matrix as base64: row by row, one bit per module, most significant bit first, rows padded to whole bytes.

## Firmware

| Method | Path | |
|---|---|---|
| `GET` | `/api/firmware` | `{"version", "slot", "previous": "0.1.0" \| null, "source": "ctsite.github.io/LampSmartBridge32/firmware", "chip": "ESP32", "build": "esp32-4mb", "ota": {"phase", "pct", "error", "version"}}`. `source` names where updates come from (host and folder of the release URL); `build` is the build's part of a release file's name |
| `POST` | `/api/firmware/check` | Read the release source: `{"latest": "0.2.0", "available": bool, "notes": ["…"]}`. `available` when the latest release is newer than the running version and has a file for this build; `notes` are the bullets of its release notes. `409 {"error": "offline"}` without Wi-Fi, `409 {"error": "busy"}` during an update, `502 {"error": "check_failed"}` when the source can't be read |
| `POST` | `/api/firmware/install` | Download and install the latest release in the background (`202`); progress in `ota`. It checks first when the last check found nothing to install. `409`: `busy`, `offline`; `502 {"error": "check_failed"}` when there is no newer release with a file for this build |
| `POST` | `/api/firmware/upload` | Raw `.bin` body (`application/octet-stream`), streamed into the other OTA slot. `200`, then the bridge restarts into it; if the new image doesn't start properly it rolls back. `400`: `not_firmware`, `wrong_chip` (with `"image_chip"` and `"chip"`), `wrong_build` (with `"image_flash"` and `"flash"`: another flash size), `unsigned`, `bad_signature`, `upload_failed`; `409 {"error": "busy"}` |

OTA progress (`ota`): `phase` is `idle`, `download`, `upload`, `verify` (the signature check), `restart`, `confirm` (a new image runs and its self-test hasn't passed yet), `done` or `rejected`. `pct` during a transfer, `null` for a download whose size neither the server nor `release.json` gives. `error` with `rejected`: `unsigned`, `bad_signature`, `not_firmware`, `wrong_chip`, `wrong_build`, `upload_failed`, `download_failed`, and `not_newer` when a downloaded release is not newer than the running version. `version` is the version being installed. How updates work: [firmware-update.md](firmware-update.md).
