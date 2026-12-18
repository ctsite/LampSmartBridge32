# LampSmartBridge

A Wi-Fi bridge on one ESP32 for ceiling lights that are controlled over Bluetooth by a phone app, such as 智光PRO. The lamp only listens to Bluetooth advertisements from the app or its remote, so it can't be reached from outside the room. The bridge sends the same advertisements and takes commands over MQTT, Tasmota style.

> **Status: early.** So far there are only tools to capture and decode what the phone app and the remote send ([tools/README.md](tools/README.md)). The bridge firmware comes next.

## Repository layout

| Path | Contents |
|---|---|
| `tools/scanner/` | Capture firmware: logs the Bluetooth advertisements an ESP32 hears |
| `tools/capture.py` | Records the capture firmware's output to a file |
| `tools/decode_capture.py` | Decodes lamp commands in a capture |

## Credits

The decoders in `tools/decode_capture.py` are ported from these projects; their licence notices are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [NicoIIT/ha-ble-adv](https://github.com/NicoIIT/ha-ble-adv) (MIT): the Zhi Jia, Zhi Guang and Zhi Mei encodings.
- [katriyda/lampsmart-pro-remote](https://github.com/katriyda/lampsmart-pro-remote) (MIT): the LampSmart Pro V3 encoding.

## License

LampSmartBridge is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. See [LICENSE](LICENSE).

SPDX-License-Identifier: `GPL-3.0-or-later`

LampSmartBridge is an independent project and is not affiliated with or endorsed by the makers of the lamps or their apps.
