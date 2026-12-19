# LampSmartBridge32

A Wi-Fi bridge on one ESP32 for ceiling lights that a phone app controls over Bluetooth, such as those of 智光PRO. Such a lamp only listens to Bluetooth advertisements from its app or remote, so it can't be reached from another room, let alone from Home Assistant or Apple Home. The bridge sends the lamp the same advertisements and takes commands from its own web page, MQTT (Tasmota style, with Home Assistant discovery) and, if you want it, HomeKit. The lamp, its app and its remote stay as they are.

<p>
<img src="site/assets/shot-lamp-en.webp" width="240" alt="A lamp on the bridge's page: on, 100%, 5750 K, with brightness and colour temperature sliders, five scenes, night light and blink">
<img src="site/assets/shot-lamps-en.webp" width="240" alt="The lamp list with three lamps, and the bridge's Wi-Fi, MQTT, HomeKit and firmware">
<img src="site/assets/shot-add-en.webp" width="240" alt="Add a Lamp: pair as a new remote, or copy from the app or remote">
</p>

Website, in English and 繁體中文: <https://ctsite.github.io/LampSmartBridge32/> (source in [`site/`](site/README.md)).

LampSmartBridge32 is free and open source. To help me test more lamps and maintain the firmware, you can [buy me a boba](https://tasict.bobaboba.me) by card without a PayPal account or [tip with PayPal](https://paypal.me/tasict).

## Status

**Tested on one lamp so far**: a ceiling light controlled by 智光PRO on an iPhone. The app sends every command in three LampSmart Pro encodings at once (v1, vi1 and v3, as [ha-ble-adv](https://github.com/NicoIIT/ha-ble-adv) names them); this lamp obeys v3 and ignores the other two.

| | |
|---|---|
| Works on that lamp | Pairing a new ID from the bridge's page; on, off, brightness and colour temperature; Blink |
| Tried without a lamp | MQTT, against a test broker on a computer: every command answered, as [docs/mqtt.md](docs/mqtt.md) says |
| Not tried yet | Scenes and night light at the lamp, Home Assistant, HomeKit pairing, and every other encoding on a real lamp |

Install a [release](https://github.com/ctsite/LampSmartBridge32/releases) as shown under [Installing](#installing), or build it yourself.

## What it does

- **Lamps.** Up to 16, each with its encoding (codec), ID and group index. Commands: on, off, brightness, colour temperature, night light, and five scenes. Encodings: LampSmart Pro v1, v2, v3 and vi1 (智光PRO), Zhi Guang (智光), Zhi Jia (智家) and Zhi Mei (智美), ported from ha-ble-adv. LampSmart Pro has no brightness or colour temperature command: the bridge sends both as one pair of cold and warm levels, as the app does.
- **Scenes.** Bright, Reading, Daylight, Cozy and Movie set brightness and colour temperature together, at a place in each lamp's own colour temperature range. On the page, over HTTP, as MQTT `Scene`, and as Home Assistant effects. For a 2700–6500 K lamp:

  | Scene | Brightness | Colour temperature |
  |---|---|---|
  | Bright | 100% | 4600 K |
  | Reading | 100% | 5750 K |
  | Daylight | 100% | 6500 K |
  | Cozy | 50% | 3100 K |
  | Movie | 15% | 3450 K |

  LampSmart Pro lamps light their cold and warm LEDs fully in the middle of the range, so Bright, in the middle, is the brightest.
- **Pairing as a new remote.** The bridge gets an ID of its own. Switch the lamp off and on at the wall; within a few seconds the bridge sends Pair in every encoding of the chosen app family, round after round for 12 seconds. A Blink test per encoding then finds the one the lamp took.
- **Copying the app.** Or, without pairing: hold the phone next to the bridge, press a button in the app, and add the lamp with the app's own encoding and ID from Listen for Signals.
- **Assumed state.** The lamp never answers. Its state is what the bridge last sent, or what it heard the app or a remote send to that lamp (a sender is linked to a lamp with "This Controls…" in Listen for Signals). Changes made with the wall switch, or with the app out of range, aren't seen.
- **MQTT**, Tasmota style, with Home Assistant discovery: each lamp is a `light` with brightness, colour temperature and effects ([docs/mqtt.md](docs/mqtt.md)).
- **HomeKit**, if you turn it on during setup or later in the settings: each lamp is a light in Apple Home. While it is off, HomeKit isn't started at all.
- **The web page** for setup and settings, in English, 繁體中文 and 日本語, with logs, firmware updates, and an HTTP API for scripts ([docs/http-api.md](docs/http-api.md)).

## How it works

The lamp has no Wi-Fi and makes no connections: it listens for Bluetooth advertisements, short non-connectable broadcasts that its app and remote send. The bridge sits within a few metres of the lamp, takes a command over Wi-Fi, and broadcasts the advertisement the app would send, in the lamp's own encoding, for long enough that the lamp catches it (400 ms by default, per lamp). Sending pauses its own listening, which otherwise picks up the app and remotes to keep each lamp's assumed state current.

## Hardware

A classic ESP32 with 4 MB of flash and no PSRAM needed, such as a NodeMCU-32S, on USB power in the lamp's room.

## Installing

Open the [installer](https://ctsite.github.io/LampSmartBridge32/install/) in Chrome or Edge on a computer, connect the ESP32 by USB and press Connect. It writes the latest release and then hands the bridge your Wi-Fi network ([how it works](docs/firmware-update.md#first-install-from-the-browser)). A bridge that already runs LampSmartBridge32 is updated and keeps its settings.

Without such a browser, download `lampsmartbridge32-<version>-esp32-4mb-factory.bin` from the [latest release](https://github.com/ctsite/LampSmartBridge32/releases/latest) and write it at offset 0 with [esptool](https://docs.espressif.com/projects/esptool/):

```sh
python -m esptool --chip esp32 write_flash 0x0 lampsmartbridge32-0.1.0-esp32-4mb-factory.bin
```

This erases the board, settings included. Then continue with [First start](#first-start). Later versions install from the bridge's Firmware tab.

## Building

ESP-IDF v5.5 and [esp-homekit-sdk](https://github.com/espressif/esp-homekit-sdk) (commit `3b1229f`). The build looks for esp-homekit-sdk in `HOMEKIT_PATH`, else in `~/esp/esp-homekit-sdk`. Keep the build directory and sdkconfig outside the source tree:

```sh
. ~/esp/esp-idf-v5.5.5/export.sh
B=~/esp/build/lsb
idf.py -B $B -DSDKCONFIG=$B/sdkconfig -DIDF_TARGET=esp32 build
idf.py -B $B -DSDKCONFIG=$B/sdkconfig -p /dev/cu.usbserial-XXXX flash monitor
```

The web page is built from `web/src/` and `i18n/` during the firmware build. `sdkconfig.defaults` only applies to a new sdkconfig: after changing it, delete `$B/sdkconfig`.

Images are signed for updates, so the build needs a signing key at `keys/signing_key_ecdsa.pem` (git-ignored). The project's own key isn't published; make one of your own with `espsecure.py generate_signing_key --version 1 --scheme ecdsa256 keys/signing_key_ecdsa.pem`. A bridge running your build then accepts updates signed with your key only, and official releases need a new install over USB ([docs/firmware-update.md](docs/firmware-update.md#signing-keys)).

## First start

1. If the installer gave the bridge your Wi-Fi, go on with step 2 from its **Visit Device** link. Otherwise the bridge opens a Wi-Fi hotspot, `LampSmartBridge32-XXXX`. Join it with a phone; the setup page opens (or go to `http://192.168.4.1`). Pick the home network.
2. On the home network, open the address the page shows (`http://lampsmartbridge32-xxxx.local`), create the admin password, and add a lamp: pair it, or copy it from the app.
3. Choose whether to use HomeKit; if so, scan the code shown with the Home app.
4. Leave the bridge within a few metres of the lamp.

## Updating

On the bridge's Firmware tab, **Check for Updates** shows the latest release and its notes, and **Install** downloads it. To install a file instead, upload `lampsmartbridge32-<version>-esp32-4mb.bin` from a release. Only firmware signed by the project is installed; anything else is refused and nothing changes. The bridge writes the new version to its other app slot and goes back to the old one unless the new version joins Wi-Fi and starts Bluetooth within 5 minutes. How it works and how a release is made: [docs/firmware-update.md](docs/firmware-update.md).

## MQTT in short

The bridge's topic is `lampsmart_<bridge ID>`, and each lamp's is below it, made from the lamp's name (`Living room` → `living_room`; a name with no ASCII letters or digits uses the lamp's uid, `l3`).

```
cmnd/lampsmart_7F3A/living_room/Power    ON
cmnd/lampsmart_7F3A/living_room/Dimmer   60
cmnd/lampsmart_7F3A/living_room/CT       370
cmnd/lampsmart_7F3A/living_room/Kelvin   3000
cmnd/lampsmart_7F3A/living_room/Scene    Reading
cmnd/lampsmart_7F3A/living_room/Night    ON
cmnd/lampsmart_7F3A/living_room/Backlog  Power ON; Dimmer 40; Kelvin 2700
cmnd/lampsmart_7F3A/living_room/State                       (empty: this lamp's state)
cmnd/lampsmart_7F3A/State                                   (empty: every lamp's state)
```

Answers come on `stat/<topic>/<lamp>/RESULT`, the lamp's state on `tele/<topic>/<lamp>/STATE` after every change, and `tele/<topic>/LWT` says `Online` or `Offline`. The MQTT page lists these examples with the bridge's own topics.

## Development

| Command | |
|---|---|
| `python3 tools/mock_server.py` | The whole HTTP API without a board, for work on the web page; `--help` lists its scenarios |
| `make -C test/host` | Host tests of the encodings, with the frames from ha-ble-adv's tests, and of the update rules |
| `python3 tools/i18n.py check` | Every UI language against the English table, and no language hard-coded in code |
| `python3 tools/build_site.py` | The website's pages from `i18n/site.json`; `--check` fails when they are out of date, `--out DIR --esp-web-tools` makes a deployable copy with the installer |
| `python3 tools/site_shots.py` | The website's screenshots, from the mock server in headless Chrome |
| `tools/capture.py`, `tools/decode_capture.py` | Record and decode what a lamp's app and remote send ([tools/README.md](tools/README.md)) |
| `python3 tools/release.py` | A release's files from a build, and the website's installer manifest and update source ([docs/firmware-update.md](docs/firmware-update.md)) |

Captures and the IDs a lamp is paired with stay out of the repository: anyone in radio range who knows an ID can control the lamp.

## Repository layout

| Path | Contents |
|---|---|
| `main/`, `components/` | The firmware. `lsb_codec` (encodings, plain C), `lsb_ble` (sending and listening), `lsb_lamp` (lamps, scenes, pairing, state), `lsb_homekit`, `lsb_web`, `lsb_mqtt`, `lsb_net`, `lsb_settings`, `lsb_log`, `lsb_ota`, `lsb_button` |
| `web/`, `i18n/` | The web page and its languages |
| `docs/` | The HTTP API, MQTT, and firmware updates and releases |
| `site/` | The website and its installer, in English and Traditional Chinese |
| `test/host/` | Host tests for the encodings and the update rules |
| `tools/` | The mock bridge, the web page and website builds, the release files, and the capture tools; `tools/scanner/` is the capture firmware |
| `.github/workflows/` | CI, releases (signed builds from a version tag) and the website on GitHub Pages |

## Credits

The encodings in `components/lsb_codec` and the decoders in `tools/decode_capture.py` are ported from these projects; their licence notices are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [NicoIIT/ha-ble-adv](https://github.com/NicoIIT/ha-ble-adv) (MIT): the LampSmart Pro, Zhi Jia, Zhi Guang and Zhi Mei encodings.
- [katriyda/lampsmart-pro-remote](https://github.com/katriyda/lampsmart-pro-remote) (MIT): the LampSmart Pro V3 decoder in `tools/decode_capture.py`.

The shell of the firmware and its web page come from [KazeBridge32](https://github.com/ctsite/KazeBridge32), by the same author.

## License

LampSmartBridge32 is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. See [LICENSE](LICENSE).

SPDX-License-Identifier: `GPL-3.0-or-later`

LampSmartBridge32 is an independent project and is not affiliated with or endorsed by the makers of the lamps or their apps. Apple Home and HomeKit are trademarks of Apple Inc.
