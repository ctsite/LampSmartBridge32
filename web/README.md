# web

Source of the bridge's web UI: the first-time setup flow and the settings pages, in one page. `tools/build_web.py` turns it into a single gzipped HTML file that the firmware serves from flash.

```
src/    index.html template, style.css, scripts
dist/   build output (not committed)
```

The strings and the languages themselves are in [`i18n/`](../i18n/README.md). The API the page talks to: [docs/http-api.md](../docs/http-api.md).

## Build

```
python3 tools/build_web.py            # writes web/dist/index.html and index.html.gz
python3 tools/build_web.py --out DIR  # writes DIR/index.html and DIR/index.html.gz
```

It prints the gzipped size and fails above 131072 bytes; keep it well under 60 KB. Python 3 with the standard library is enough; there is no Node.js step. The build also fails when a script uses a string key that a table lacks, or a table has a key no script uses.

## Mock bridge

```
python3 tools/mock_server.py --port 8090
```

It rebuilds the page whenever a file under `web/src/` or `i18n/` changes and answers the whole API with made-up data. Open:

- `http://localhost:8090/`: the page as seen from the setup hotspot.
- `http://127.0.0.1:8090/`: the page as seen from the home network. After joining Wi-Fi, the mock reports this address as the bridge's new one, so the joined screen's automatic move works in one desktop browser.

The admin password is `lampsmart` when a scenario starts with one set. Every request other than `GET` needs the header `X-LampSmart: 1`, as on the bridge.

Scenarios choose the outcome of each action. Start with `--scenario mode=normal,admin=set`, or change them while it runs by opening `http://127.0.0.1:8090/api/mock?wifi=not_found` (or `POST /api/mock` with a JSON object). `/api/mock/reset` starts over. Changing `mode`, `admin` or `lamps` resets the fake bridge. `python3 tools/mock_server.py --help` lists them all:

| Scenario | Values (first is the default) |
|---|---|
| `mode` | `setup`, `normal` |
| `admin` | `unset`, `set`, `declined` |
| `via` | `auto` (by host name), `hotspot`, `home` |
| `wifi` | `ok`, `wrong_password`, `not_found`, `no_ip` |
| `lamps` | `some` (three lamps in normal mode), `none` |
| `listen` | `hears` (an unknown app ID, a remote and an app a lamp follows, plus undecoded adverts), `quiet` (undecoded adverts only) |
| `mqtt` | `ok`, `error` |
| `upload` | `auto`, `ok`, `not_firmware`, `wrong_chip`, `upload_failed`, `busy`, `rollback`. `auto` decides by content: no `0xE9` first byte is `not_firmware`; the text `CHIP-S3`, `BROKEN` or `ROLLBACK` in the file picks the matching outcome |
| `sessions` | `drop`, `keep`: whether restarts end the login session |
| `homekit` | `ok` (a Home app pairs 20 s after the code is shown), `unpaired`, `no_memory`, `failed` |

Pairing sends for 12 seconds, round after round, then waits for the test. In normal mode the app changes the first lamp now and then, so "Set from the app" shows up. Restarts (firmware, HomeKit off, removing HomeKit pairings, Restart Bridge, Erase) take the mock offline for a few seconds, like the real bridge, and start its log over. The HomeKit QR code only looks like one.

## How the page works

- State lives in one object `S`. Each screen is a function in `V` that returns an HTML string; `R()` schedules a redraw and `morph()` patches the live DOM, so focus, caret and scroll positions survive the once-a-second refresh.
- Events are delegated: `data-a` names a click action in `A`, `data-f` a form submit action, `data-i` an input handler in `I`.
- `ENTER[screen]` runs on entering a screen and `LEAVE[screen]` on leaving it (pairing and listening stop when their screens are left). `POLL[screen]` is `[ms, fn]`, or `[fn giving ms, fn]`; there are no live updates, only polling.
- Setup screens live in state only; the settings pages use the URL hash (`#lamps`, `#lamp/<uid>`, `#add`, `#listen`, `#info`, `#logs`, `#mqtt`, `#homekit`, `#fw`).
- A lamp's state is the bridge's assumed state: what it last sent, or last heard the app or a remote send. The page says so, and shows where it came from and when.
- Strings come from `t('key', {placeholder})`. `tn('key', n)` picks `key0` (if present) or the form for the language's plural category (`key1`, `keyN`, `keyFew`…). `te('rr.', code)` shows a code the bridge reports, and the code itself when no key exists. `T()` and `Tn()` return HTML-escaped text. Table rules, plural forms and how to add a language are in [i18n/README.md](../i18n/README.md); the build checks them. Never write a language code, a language's name or translated text in a script: they come from `i18n/`.
- Codec names (`zhiguang_v2`…) are shown as they are. App families get names and a one-character mark from the tables (`fam.<id>`, `famMk.<id>`); an unknown family shows its ID.
- No `localStorage`, no pop-up windows, and nothing depends on a download, so the page works in captive-portal mini-browsers.
- System fonts only, and no request leaves the bridge.

## Files

| File | What |
|---|---|
| `index.html` | the template: `@LANG@`, `/*@CSS@*/` and `/*@JS@*/` are filled in by the build |
| `style.css` | the whole look, light and dark; `/*@FONTS@*/` gets each language's font stack |
| `core.js` | state, strings, the API helper, redraws, polling, waiting out a restart |
| `views.js` | icons, building blocks (rows, cards, switches, sheets), the header and tab bar |
| `setup.js` | setup: welcome, Wi-Fi, joining, joined, first lamp, done |
| `lamps.js` | the lamp list and page, commands, adding a lamp (pairing, copying), listening, following |
| `settings.js` | sign-in and password, bridge information, logs, MQTT, firmware |
| `homekit.js` | the HomeKit setup step and its settings page |
| `main.js` | start-up, routing and the shared actions |
