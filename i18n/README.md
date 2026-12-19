# i18n

Every language of the bridge's web UI, as data. No code names a language: `tools/build_web.py`, `tools/mock_server.py` and the page itself read this folder through `tools/i18n.py`, and the firmware checks only the form of a stored language code. `python3 tools/i18n.py check` fails when code does name one, and when firmware or page sources hold text in a language.

```
languages.json   the registry: every language, in menu order
ui/<code>.json   the web UI strings, one table per language
site.json        the project website's copy, in the languages the site has (site/README.md)
```

Besides the data itself, `check` lints two sets of files:

- **A language named in code**: a quoted code of a language other than the default, a `:lang()` selector for one, or a language's name or label in its own script. It searches `web/src/` (scripts, styles and the HTML shell), `tools/*.py` other than `i18n.py` itself, and the C sources of `lsb_web` and `lsb_settings`.
- **Text in a language** (Han, kana, hangul or full-width forms): it searches every firmware source (`.c`, `.h` and `.cpp` under `components/`, and `main/`) and the scripts and styles of `web/src/`.

Nothing else is searched: not the docs, and for text, not the HTML shell (`web/src/*.html`) or the tools. The mock bridge's made-up network and lamp names are in Chinese and Japanese on purpose, to show user text in another script.

## Adding a language

1. Add an entry to `languages.json`.
2. Copy `ui/en.json` to `ui/<code>.json` and translate the values.
3. Run `python3 tools/i18n.py check` and `python3 tools/build_web.py`.

No other file changes. `python3 tools/i18n.py selftest` proves it: it adds a machine-made language (`en-XA`, accented English) to a copy of this folder and builds the page from it. To see that language in the mock bridge, which shows any text that bypasses the tables, run:

```
python3 tools/i18n.py pseudo --out /path/outside/the/repo
python3 tools/mock_server.py --i18n /path/outside/the/repo
```

Then pick it in the language menu.

**Size is the real limit.** The page carries every table built into it and must stay within 128 KB gzipped, and should stay well under 60 KB. A language costs about 6–7 KB. `python3 tools/i18n.py stats` shows what each one adds. `tools/build_web.py --langs` and `--default-lang` build a page with fewer languages; this folder still holds all of them.

## languages.json

| Field | Meaning |
|---|---|
| `default` | The language used when nothing matches, and the reference table that every other table is checked against |
| `code` | The permanent ID: the value stored on the bridge (`/api/lang`) and the table's file name. Never change it after a release. It is a language tag of at most 15 characters (`en`, `zh-Hant`, `pt-BR`) |
| `label` | The short name on the globe button (`EN`, `繁中`) |
| `name` | The name in the language menu, written in the language itself |
| `html` | The root element's `lang` (`zh-Hant-TW`), so browsers pick the right glyphs |
| `match` | Lowercase prefixes of the browser's first language tag that select this language. The longest matching prefix wins, and a prefix may belong to one language only. `[]` for the default language |
| `plural` | The [CLDR plural categories](https://cldr.unicode.org/index/cldr-spec/plural-rules) the language's count strings have: `["one", "other"]` for English, `["other"]` for Chinese and Japanese, `["one", "few", "many", "other"]` for Russian. Always includes `other` |
| `han_text` | The `lang` given to user text written in Han characters only, such as a lamp named in Chinese, while this UI language is shown. Han characters alone don't say which language they are |
| `font` | The page's font stack for this language. The build turns it into a `:lang()` rule |

`text_scripts` gives user text a `lang` from its characters: kana is Japanese, hangul Korean, and `null` means "Han only": use the UI language's `han_text`.

`detect_tests` are browser tags and the language each must give. The check runs them against `match`: `ja…` is Japanese; `zh-TW`, `zh-HK`, `zh-MO` and `zh-Hant…` are Traditional Chinese; everything else is English.

## ui/<code>.json

A flat object of keys to strings, or to lists of strings when the page shows a list (setup steps, tips). Every table has the default table's keys, the same list lengths and the same `{placeholders}`, except count strings. `tools/build_web.py` fails when a script asks for a key the default table lacks, or when no script mentions a key. A key that appears in a script only as some other string, such as an action name, still counts as mentioned.

**Count strings** (`tn('nLamps', n)`) have one key per plural form: the stem plus `1` (one), `N` (other), `Zero`, `Two`, `Few` or `Many`, for exactly the categories the language lists in `plural`. The page asks the browser (`Intl.PluralRules`) which category a number falls in, and uses `N` when a form is missing. A form may leave out `{n}` (English `times1` is "once") but has the other form's other placeholders. A stem plus `0` is an optional text for none ("Starting…" before the first pairing round). It is not a plural form, so every table has it when the default table does.

**Codes the bridge reports** (a restart reason, an MQTT error, the last command heard, an app family) are key families such as `rr.power_on`, read with `te('rr.', code)`. A code a table doesn't have, for example from a newer bridge, shows as the code itself.

**Times ago** are three keys, `…S`, `…M` and `…H` ("{n} s ago", "{n} min ago", "{n} h ago"), picked by the page.

Text the page shows comes from here, never from a literal in the scripts. That includes units (`u.k`: `{n} K`) and labels that happen to read the same in every language today (`hkName`: `HomeKit`), since another language may write them differently. The exceptions are names shown as they are: codec names, product and protocol names on the bridge information page (ESP-IDF, PSRAM), and the bridge's own name.

zh-Hant follows Taiwan usage (燈具, 橋接器, 韌體, 「家庭」App) with full-width punctuation; ja uses 照明, ブリッジ and 「ホーム」App. App families are written as their apps are: 智光, 智家, 智美, with the romanised name in English.
