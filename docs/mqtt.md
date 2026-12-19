# MQTT

MQTT is optional and off until it is set up on the MQTT page. Topics follow Tasmota's layout, so tools that know Tasmota read them without changes.

## Topic names

The bridge has a **device topic**, `<topic>`: `lampsmart_<bridge ID>` (`lampsmart_7F3A`) unless one is set on the MQTT page (1 to 32 letters, digits, `-` or `_`). It is also the MQTT client ID.

Each lamp is a level below it: `<dt>` is `<topic>/<lamp topic>`. A lamp's topic comes from its name: lowercase ASCII letters and digits, anything else as one `_` (`Living room` → `living_room`). A name with no ASCII letters or digits (`客廳`) uses the lamp's uid (`l3`). A topic another lamp already has gets `_2`, `_3`, and so on. Renaming a lamp changes its topic.

| Topic | Direction | Payload |
|---|---|---|
| `cmnd/<dt>/<Command>` | to the bridge | below; an empty payload asks for the current value |
| `stat/<dt>/RESULT` | from the bridge | `{"POWER": "ON"}`, `{"Dimmer": 80}`, …; errors as `{"Command": "Error", "Error": "<code>", "Input": "<Command>"}` |
| `tele/<dt>/STATE` | from the bridge | the lamp's assumed state, after every change and every telemetry interval |
| `tele/<topic>/LWT` | from the bridge, retained | `Online`, or `Offline` (the MQTT last will) |
| `tele/<topic>/STATE` | from the bridge | `{"UptimeSec", "Heap", "RSSI", "Lamps"}`, every telemetry interval |

## Commands

| Command | Payload | |
|---|---|---|
| `Power` | `ON`, `OFF`, `TOGGLE` (or `1`, `0`, `2`) | |
| `Dimmer` | `0`–`100` | `0` turns the lamp off; anything else turns it on at that brightness |
| `CT` | `153`–`500` mireds, as Tasmota | clamped to the lamp's colour temperature range |
| `Kelvin` | `1000`–`10000` | the same in kelvin (not a Tasmota command) |
| `Scene` | a scene's name (`Reading`, any case) or number from `1` | on, at the scene's brightness and colour temperature; empty asks which scene the lamp is in (`{"Scene": "Reading"}` or `null`) |
| `Night` | `ON`, `OFF` | the night light; `OFF` goes back to the normal light |
| `Effect` | `Night`, a scene's name, anything else | for Home Assistant's effect list: the night light, the scene, or back to the normal light |
| `Backlog` | `Power ON; Dimmer 40; CT 370` | Tasmota's: the commands one after another, each with its own `RESULT`. A brightness and colour temperature that wait for the lamp together go out as one change |
| `State` | empty | the lamp's assumed state, on `stat/<dt>/RESULT` and `tele/<dt>/STATE` |
| `Pair`, `Unpair`, `Blink` | any | as the buttons on the lamp's page. Pairing needs the lamp switched on within a few seconds before |

The bridge's own topic takes one command, `cmnd/<topic>/State` (or `Status`), empty payload: every lamp's assumed state in one answer on `stat/<topic>/RESULT`, keyed by lamp topic, with the bridge's telemetry:

```json
{"UptimeSec": 3600, "Heap": 81000, "RSSI": -54, "Lamps": {"bedroom": {"POWER": "ON", "Dimmer": 100, "CT": 174, "Kelvin": 5750,
 "Night": "OFF", "Scene": "Reading", "Source": "bridge", "Name": "Bedroom"}}}
```

Error codes: `bad_value`, `unsupported` (the lamp's codec has no such command), `unknown_command`, `busy`.

LampSmart Pro lamps have no brightness or colour temperature command of their own: `Dimmer`, `CT` and `Kelvin` go out as cold and warm levels, as their app sends them (see `docs/http-api.md`).

The scenes, the same as on the lamp's page (`docs/http-api.md` lists their values): `Bright`, `Reading`, `Daylight`, `Cozy`, `Movie`.

Examples, for a lamp whose topic is `bedroom` on a bridge whose topic is `lampsmart_7F3A`:

```
cmnd/lampsmart_7F3A/bedroom/Power     ON
cmnd/lampsmart_7F3A/bedroom/Dimmer    60
cmnd/lampsmart_7F3A/bedroom/Kelvin    3000
cmnd/lampsmart_7F3A/bedroom/Scene     Reading
cmnd/lampsmart_7F3A/bedroom/Backlog   Dimmer 30; Kelvin 2700
cmnd/lampsmart_7F3A/bedroom/State
cmnd/lampsmart_7F3A/State
```

## State

```json
{"POWER": "ON", "Dimmer": 80, "CT": 250, "Kelvin": 4000, "Night": "OFF", "Scene": null, "Source": "app"}
```

`Scene` is the scene the state is in, if any. The lamps never report anything. The state is what the bridge last sent, or last heard the app or a remote send to the lamp (`Source`: `bridge`, `app`, `remote`, or `null` when nothing is known). A change made at the wall switch, or by an app out of the bridge's radio range, doesn't show.

## Home Assistant

With discovery on (the default), each lamp is a `light` entity at `homeassistant/light/<dt>/config`, retained, with brightness, colour temperature and effects where the lamp's codec has them: `Night` and the scenes. Its unique ID is `lampsmartbridge32_<bridge ID>_<uid>`, so it survives renaming. Availability follows the bridge's LWT. Discovery is published 2 s after each connection; a removed lamp's config is cleared.
