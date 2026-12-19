#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the project website's pages from i18n/site.json.

Two pages per language, the landing page and the install page: English at
site/index.html and site/install/index.html, Traditional Chinese under
site/zh-TW/. All copy is in i18n/site.json; the scene names come from the
bridge's own UI strings (i18n/ui/), and the scenes' values from the
firmware's table (components/lsb_lamp/src/lsb_lamp.c), so the site can't
drift from either. Assets are named with a hash of their content, so run
this after changing anything under site/assets/ too.

    python3 tools/build_site.py            # write the pages into site/
    python3 tools/build_site.py --check    # fail if site/ is out of date
    python3 tools/build_site.py --out DIR [--esp-web-tools]
                                           # a complete copy of the site in DIR

The install pages offer the release that tools/release.py site laid out in
DIR/firmware/ (manifest.json and the parts). The committed pages never carry
a release, and say that none is out yet. --esp-web-tools also downloads the
pinned ESP Web Tools from the npm registry, checks it against its pinned
sha512 and unpacks its web bundle and licence into DIR/assets/esp-web-tools/.
"""

import argparse
import base64
import hashlib
import html
import io
import json
import re
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SITE = ROOT / "site"
TEXT = ROOT / "i18n" / "site.json"
UI = ROOT / "i18n" / "ui"
LAMP_C = ROOT / "components" / "lsb_lamp" / "src" / "lsb_lamp.c"

REPO = "https://github.com/ctsite/LampSmartBridge32"
REPO_NAME = REPO.split("github.com/", 1)[1]
BLOB = REPO + "/blob/main/"
BASE = "https://ctsite.github.io/LampSmartBridge32/"
# Where people can support the project, as on KazeBridge32's site.
SUPPORT_BOBA = "https://tasict.bobaboba.me"
SUPPORT_PAYPAL = "https://paypal.me/tasict"
# The colour temperature range the scene table is worked out for.
CT_RANGE = (2700, 6500)
NOT_DEPLOYED = ("README.md", ".DS_Store")
# Each language's pages, under its folder.
PAGES = ("", "install/")

# ESP Web Tools, pinned by version and by the npm tarball's integrity hash, as
# on KazeBridge32's site. To bump: npm view esp-web-tools@<version> dist.integrity
EWT_VERSION = "10.5.2"
EWT_INTEGRITY = "sha512-i5qsHv1bnrb/9gmKEN7qIaDTMOMy6OctrgFVXStrU2s79erY2Z7IKydveNk0eDhQTarfwyR4eXspOUIF6kYawg=="
EWT_URL = "https://registry.npmjs.org/esp-web-tools/-/esp-web-tools-%s.tgz"
EWT_DIR = "assets/esp-web-tools"


class Error(Exception):
    pass


def esc(s):
    return html.escape(str(s), quote=True)


def stamp(name):
    """assets/x.css -> assets/x.css?v=<hash of its content>."""
    data = (SITE / name).read_bytes()
    return "%s?v=%s" % (name, hashlib.sha256(data).hexdigest()[:10])


MARKUP = re.compile(r"`([^`]+)`|\*\*(.+?)\*\*|\[([^\]]+)\]\(([^)\s]+)\)")


def rich(s, **values):
    """Copy to HTML: `code`, **bold** and [text](url); {repo}, {blob} and
    the named values expand."""
    s = s.replace("{repo}", REPO).replace("{blob}", BLOB)
    for k, v in values.items():
        s = s.replace("{%s}" % k, str(v))
    out, pos = [], 0
    for m in MARKUP.finditer(s):
        out.append(esc(s[pos:m.start()]))
        if m.group(1) is not None:
            out.append("<code>%s</code>" % esc(m.group(1)))
        elif m.group(2) is not None:
            out.append("<strong>%s</strong>" % rich(m.group(2)))
        else:
            out.append('<a href="%s">%s</a>' % (esc(m.group(4)), rich(m.group(3))))
        pos = m.end()
    out.append(esc(s[pos:]))
    return "".join(out)


def headline(s):
    return "<br>".join(rich(part) for part in s.split("\n"))


def scenes():
    """The firmware's scenes: (id, brightness, kelvin at CT_RANGE)."""
    src = LAMP_C.read_text(encoding="utf-8")
    table = re.search(r"SCENES\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not table:
        raise Error("no SCENES table in %s" % LAMP_C.relative_to(ROOT))
    lo, hi = CT_RANGE
    out = []
    for sid, _name, bri, pct in re.findall(r'\{"(\w+)",\s*"([^"]+)",\s*(\d+),\s*(\d+)\}', table.group(1)):
        k = lo + ((hi - lo) * int(pct) + 50) // 100  # as lsb_lamp_scene_ct_k
        out.append((sid, int(bri), min(max((k + 25) // 50 * 50, lo), hi)))
    if not out:
        raise Error("the SCENES table has no entries")
    return out


# The lamp's light, warm to cool, as the UI draws it (--glow in web/src/style.css).
GLOW = [(0.0, (0xFF, 0xAE, 0x45)), (0.48, (0xFF, 0xD5, 0x8F)), (1.0, (0xEA, 0xF1, 0xFF))]


def light_colour(k):
    """A swatch colour for k kelvin on the scene table's range."""
    x = min(max((k - CT_RANGE[0]) / (CT_RANGE[1] - CT_RANGE[0]), 0.0), 1.0)
    for (x0, c0), (x1, c1) in zip(GLOW, GLOW[1:]):
        if x <= x1:
            f = (x - x0) / (x1 - x0)
            return "#%02x%02x%02x" % tuple(round(a + (b - a) * f) for a, b in zip(c0, c1))
    return "#%02x%02x%02x" % GLOW[-1][1]


ICONS = {
    "web": '<rect x="3" y="4.5" width="18" height="15" rx="2.5"/><path d="M3 9h18M6.5 6.8h.01M9 6.8h.01"/>',
    "mqtt": '<circle cx="12" cy="16" r="1.6"/><path d="M8.2 12.4a5.4 5.4 0 0 1 7.6 0M5.3 9.5a9.5 9.5 0 0 1 13.4 0M2.5 6.6a13.5 13.5 0 0 1 19 0"/>',
    "ha": '<path d="M3.5 11 12 3.5l8.5 7.5V20a.8.8 0 0 1-.8.8H4.3a.8.8 0 0 1-.8-.8z"/><circle cx="12" cy="13" r="1.6"/><path d="M12 14.6v6.2M12 16.8l-2.6-1.8M12 18.3l2.6-1.8"/>',
    "home": '<path d="M3.5 11 12 3.5l8.5 7.5V20a.8.8 0 0 1-.8.8H4.3a.8.8 0 0 1-.8-.8z"/><path d="M9.5 20.8v-5.3a2.5 2.5 0 0 1 5 0v5.3"/>',
    "you": '<rect x="6.5" y="2.5" width="11" height="19" rx="2.5"/><path d="M10.5 18.5h3"/>',
    "chip": '<rect x="6" y="6" width="12" height="12" rx="1.8"/><path d="M9 2.5v3.5M12 2.5v3.5M15 2.5v3.5M9 18v3.5M12 18v3.5M15 18v3.5M2.5 9H6M2.5 12H6M2.5 15H6M18 9h3.5M18 12h3.5M18 15h3.5"/>',
    "lamp": '<path d="M5 6.5h14"/><path d="M6.5 6.5a5.5 5.5 0 0 0 11 0"/><path d="M12 15.5v3.5M8 14.5l-1.6 2.8M16 14.5l1.6 2.8"/>',
    "check": '<path d="M5 12.5l4.2 4.2L19 7"/>',
    "dash": '<path d="M7 12h10"/>',
    "info": '<circle cx="12" cy="12" r="9"/><path d="M12 11v5.5M12 7.5h.01"/>',
}


def icon(name, size=24, cls=""):
    return ('<svg%s viewBox="0 0 24 24" width="%d" height="%d" aria-hidden="true" fill="none" stroke="currentColor" '
            'stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">%s</svg>'
            % (' class="%s"' % cls if cls else "", size, size, ICONS[name]))


GLOBE = ('<svg viewBox="0 0 20 20" width="16" height="16" aria-hidden="true" fill="none" stroke="currentColor" '
         'stroke-width="1.5"><circle cx="10" cy="10" r="7.5"/><path d="M2.5 10h15M10 2.5c2.2 2.3 3.2 4.8 3.2 7.5'
         's-1 5.2-3.2 7.5c-2.2-2.3-3.2-4.8-3.2-7.5s1-5.2 3.2-7.5z"/></svg>')
GH_MARK = ('<svg viewBox="0 0 24 24" width="24" height="24" aria-hidden="true" fill="currentColor"><path d="M12 .5C5.65.5.5 '
           '5.65.5 12c0 5.08 3.29 9.39 7.86 10.91.58.1.79-.25.79-.56v-2c-3.2.7-3.87-1.37-3.87-1.37-.52-1.33-1.28-1.68-'
           '1.28-1.68-1.04-.71.08-.7.08-.7 1.15.08 1.76 1.18 1.76 1.18 1.03 1.76 2.69 1.25 3.35.96.1-.74.4-1.25.73-1.54-'
           '2.56-.29-5.24-1.28-5.24-5.68 0-1.25.45-2.28 1.18-3.08-.12-.29-.51-1.46.11-3.04 0 0 .97-.31 3.17 1.18a11 11 0 0 1 '
           '5.77 0c2.2-1.49 3.17-1.18 3.17-1.18.62 1.58.23 2.75.11 3.04.74.8 1.18 1.83 1.18 3.08 0 4.41-2.69 5.38-5.25 '
           '5.67.41.36.78 1.06.78 2.14v3.17c0 .31.21.67.8.56A11.5 11.5 0 0 0 23.5 12C23.5 5.65 18.35.5 12 .5z"/></svg>')


def redirect_script(langs, pg):
    """Send a first visit to the page in the browser's language, unless one was picked."""
    up = "../" * pg.count("/")
    table = [[prefix, up + info["dir"] + pg] for code, info in langs.items() for prefix in info.get("detect", [])]
    return ("<script>\ntry {\n  if (!localStorage.getItem('lang')) {\n"
            "    var t = ((navigator.languages && navigator.languages[0]) || navigator.language || '').toLowerCase();\n"
            "    var m = %s, to = '';\n"
            "    for (var i = 0; i < m.length; i++) if (t.indexOf(m[i][0]) === 0) { to = m[i][1]; break; }\n"
            "    if (to) location.replace(to + location.search + location.hash);\n"
            "  }\n} catch (e) { /* storage blocked: stay on this page */ }\n</script>\n"
            % json.dumps(table, ensure_ascii=False))


def frame(langs, code, t, pg, title, desc, main, extra_head=()):
    """A whole page: head, header, main and footer. pg is the page's folder
    under the language's ("" or "install/")."""
    info = langs[code]
    path = info["dir"] + pg
    up = "../" * path.count("/")
    a = lambda name: up + stamp(name)  # noqa: E731
    home = "../" * pg.count("/") or "./"
    here = BASE + path

    head = ['<!doctype html>', '<!-- SPDX-License-Identifier: GPL-3.0-or-later -->',
            '<!-- Generated by tools/build_site.py from i18n/site.json. Do not edit. -->',
            '<html lang="%s">' % info["lang"], '<head>', '<meta charset="utf-8">',
            '<meta name="viewport" content="width=device-width, initial-scale=1">',
            '<title>%s</title>' % esc(title),
            '<meta name="description" content="%s">' % esc(desc),
            '<link rel="canonical" href="%s">' % here]
    for c, other in langs.items():
        head.append('<link rel="alternate" hreflang="%s" href="%s%s%s">' % (other["hreflang"], BASE, other["dir"], pg))
    head += ['<link rel="alternate" hreflang="x-default" href="%s%s">' % (BASE, pg),
             '<meta property="og:site_name" content="LampSmartBridge32">',
             '<meta property="og:type" content="website">',
             '<meta property="og:title" content="%s">' % esc(title),
             '<meta property="og:description" content="%s">' % esc(desc),
             '<meta property="og:url" content="%s">' % here,
             '<meta property="og:locale" content="%s">' % info["og_locale"],
             '<meta name="theme-color" content="#faf6ef" media="(prefers-color-scheme: light)">',
             '<meta name="theme-color" content="#16120d" media="(prefers-color-scheme: dark)">',
             '<link rel="icon" href="%s" type="image/svg+xml">' % a("assets/icon.svg"),
             '<link rel="stylesheet" href="%s">' % a("assets/site.css")]
    if not info["dir"]:
        head.append(redirect_script(langs, pg).rstrip("\n"))
    head += list(extra_head)
    head += ['<script src="%s" defer></script>' % a("assets/site.js"), '</head>']

    menu = "".join('<li><a href="%s" hreflang="%s" lang="%s" data-lang="%s"%s>%s</a></li>'
                   % (up + other["dir"] + pg or "./", other["hreflang"], other["lang"], c,
                      ' aria-current="page"' if c == code else "", esc(other["name"]))
                   for c, other in langs.items())
    gh_label = esc(t["gh_label"].replace("{repo}", REPO_NAME))
    body = ['<body>', '<a class="skip" href="#main">%s</a>' % esc(t["skip"]),
            '<header class="wrap masthead">',
            '  <a class="wordmark" href="%s"><img src="%s" alt="" width="28" height="28">LampSmartBridge32</a>'
            % (home, a("assets/icon.svg")),
            '  <a class="nav hide-s" href="%sinstall/"%s>%s</a>'
            % (home, ' aria-current="page"' if pg == "install/" else "", esc(t["nav_install"])),
            '  <a class="nav hide-s" href="%s">%s</a>' % (BLOB + "docs/mqtt.md", esc(t["nav_docs"])),
            '  <a class="tip" href="%s" aria-label="%s" title="%s"><img src="%s" width="24" height="24" alt="">'
            '<span>%s</span></a>' % (SUPPORT_BOBA, esc(t["support_boba"]), esc(t["support_boba"]), a("assets/boba.png"),
                                    esc(t["support_boba"])),
            '  <details class="lang"><summary aria-label="%s">%s<span>%s</span></summary><ul>%s</ul></details>'
            % (esc(t["lang_menu"]), GLOBE, esc(info["short"]), menu),
            '  <a class="gh" href="%s" aria-label="%s" title="%s">%s<span class="hide-s">%s</span></a>'
            % (REPO, gh_label, gh_label, GH_MARK, REPO_NAME),
            '</header>', '', '<main id="main">']
    body += main
    body += ['</main>', '',
             '<footer class="wrap foot">%s</footer>' % "".join("<p>%s</p>" % rich(p) for p in t["foot"]),
             '</body>', '</html>', '']
    return "\n".join(head + body)


def landing(code, t, ui, scene_rows):
    """The landing page's main."""
    up = "../" * t["_dir"].count("/")
    a = lambda name: up + stamp(name)  # noqa: E731
    body = []

    # Hero.
    shot = lambda name: a("assets/shot-%s-%s.webp" % (name, code))  # noqa: E731
    body += ['<section class="wrap hero" aria-labelledby="hero-title">',
             '  <div class="hero-copy">',
             '    <h1 id="hero-title">%s</h1>' % headline(t["h1"]),
             '    <p class="lede">%s</p>' % rich(t["lede"]),
             '    <div class="actions"><a class="btn" href="#start">%s</a><a href="#mqtt">%s</a><a href="#how">%s</a></div>'
             % (esc(t["cta_start"]), esc(t["cta_mqtt"]), esc(t["cta_how"])),
             '    <p class="status">%s<span><strong class="tag">%s</strong> %s</span></p>'
             % (icon("info", 20), esc(t["status_label"]), rich(t["status"])),
             '  </div>',
             '  <figure class="hero-phone"><div class="glow" aria-hidden="true"></div>'
             '<img class="phone" src="%s" width="390" height="844" alt="%s"></figure>'
             % (shot("lamp"), esc(t["shot_lamp_alt"])),
             '</section>', '']

    # How it works.
    flow = [("you", t["flow_you"]), None, ("chip", "ESP32"), None, ("lamp", t["flow_lamp"])]
    links = iter([t["flow_wifi"], t["flow_bt"]])
    flow_html = []
    for item in flow:
        if item is None:
            flow_html.append('<li class="hop" aria-hidden="true"><span>%s</span></li>' % esc(next(links)))
        else:
            flow_html.append('<li class="node">%s<span>%s</span></li>' % (icon(item[0], 28), esc(item[1])))
    body += ['<section class="band" id="how" aria-labelledby="h-how"><div class="wrap">',
             '  <h2 id="h-how">%s</h2>' % esc(t["how_h2"]),
             '  <p class="intro">%s</p>' % rich(t["how_intro"]),
             '  <ol class="flow" aria-label="%s">%s</ol>' % (esc(t["flow_label"]), "".join(flow_html)),
             '  <ol class="steps">%s</ol>' % "".join('<li><h3>%s</h3><p>%s</p></li>' % (esc(h), rich(p))
                                                     for h, p in t["how_steps"]),
             '  <p class="note">%s</p>' % rich(t["how_note"]),
             '</div></section>', '']

    # Which lamps.
    rows = []
    for enc, who, tested in t["lamps_rows"]:
        mark = ('<span class="chip ok">%s%s</span>' % (icon("check", 16), esc(t["tested"])) if tested else
                '<span class="chip">%s%s</span>' % (icon("dash", 16), esc(t["not_yet"])))
        rows.append('<tr><th scope="row">%s</th><td>%s</td><td>%s</td></tr>' % (rich(enc), rich(who), mark))
    body += ['<section class="band alt" id="lamps" aria-labelledby="h-lamps"><div class="wrap">',
             '  <h2 id="h-lamps">%s</h2>' % esc(t["lamps_h2"]),
             '  <p class="intro">%s</p>' % rich(t["lamps_intro"]),
             '  <div class="table"><table><thead><tr>%s</tr></thead><tbody>%s</tbody></table></div>'
             % ("".join('<th scope="col">%s</th>' % esc(c) for c in t["lamps_cols"]), "".join(rows)),
             '  <div class="split">',
             '    <div><h3>%s</h3><p>%s</p><p>%s</p></div>' % (esc(t["add_h3"]), rich(t["add_pair"]), rich(t["add_copy"])),
             '    <figure><img class="phone small" src="%s" width="390" height="844" alt="%s" loading="lazy"></figure>'
             % (shot("add"), esc(t["shot_add_alt"])),
             '  </div>',
             '</div></section>', '']

    # Ways to control it.
    cards = "".join('<li class="card">%s<h3>%s</h3><p>%s</p></li>' % (icon(i, 28, "card-icon"), esc(h), rich(p))
                    for i, h, p in t["control_cards"])
    body += ['<section class="band" id="control" aria-labelledby="h-control"><div class="wrap">',
             '  <h2 id="h-control">%s</h2>' % esc(t["control_h2"]),
             '  <p class="intro">%s</p>' % rich(t["control_intro"]),
             '  <div class="split wide">',
             '    <ul class="cards">%s</ul>' % cards,
             '    <figure><img class="phone small" src="%s" width="390" height="844" alt="%s" loading="lazy"></figure>'
             % (shot("lamps"), esc(t["shot_lamps_alt"])),
             '  </div>',
             '</div></section>', '']

    # Scenes.
    srows = []
    for sid, bri, k in scene_rows:
        name = ui.get("scene." + sid)
        if not name:
            raise Error("i18n/ui has no scene.%s for %s" % (sid, code))
        srows.append('<tr><th scope="row"><span class="swatch" style="background:%s" aria-hidden="true"></span>%s</th>'
                     '<td>%d%%</td><td>%d K</td></tr>' % (light_colour(k), esc(name), bri, k))
    body += ['<section class="band alt" id="scenes" aria-labelledby="h-scenes"><div class="wrap">',
             '  <h2 id="h-scenes">%s</h2>' % esc(ui["scenes"]),
             '  <p class="intro">%s</p>' % rich(t["scenes_intro"].replace("{lo}", str(CT_RANGE[0]))
                                                .replace("{hi}", str(CT_RANGE[1]))),
             '  <div class="table narrow"><table><thead><tr>%s</tr></thead><tbody>%s</tbody></table></div>'
             % ("".join('<th scope="col">%s</th>' % esc(c) for c in t["scenes_cols"]), "".join(srows)),
             '  <p class="note">%s</p>' % rich(t["scenes_note"]),
             '</div></section>', '']

    # MQTT.
    dt = "cmnd/lampsmart_7F3A/living_room/"
    lines = [(dt + "Power", "ON"), (dt + "Dimmer", "60"), (dt + "Kelvin", "3000"), (dt + "Scene", "Reading"),
             (dt + "Backlog", "Power ON; Dimmer 40; Kelvin 2700"), ("cmnd/lampsmart_7F3A/State", None)]
    width = max(len(topic) for topic, _ in lines) + 2
    code_lines = []
    for topic, payload in lines:
        pay = ('<span class="pl">%s</span>' % esc(payload) if payload is not None
               else '<span class="cm"># %s</span>' % esc(t["mqtt_state_comment"]))
        code_lines.append("%s%s" % (esc(topic.ljust(width)), pay))
    body += ['<section class="band" id="mqtt" aria-labelledby="h-mqtt"><div class="wrap">',
             '  <h2 id="h-mqtt">%s</h2>' % esc(t["mqtt_h2"]),
             '  <p class="intro">%s</p>' % rich(t["mqtt_intro"]),
             '  <pre class="code" aria-label="%s"><code>%s</code></pre>' % (esc(t["mqtt_label"]), "\n".join(code_lines)),
             '  <p>%s</p>' % rich(t["mqtt_answer"]),
             '  <p>%s</p>' % rich(t["mqtt_more"]),
             '</div></section>', '']

    # Setting up.
    body += ['<section class="band" id="start" aria-labelledby="h-start"><div class="wrap">',
             '  <h2 id="h-start">%s</h2>' % esc(t["start_h2"]),
             '  <ol class="steps numbered">%s</ol>' % "".join('<li><h3>%s</h3><p>%s</p></li>' % (esc(h), rich(p))
                                                              for h, p in t["start_steps"]),
             '  <p class="actions"><a class="btn" href="install/">%s</a></p>' % esc(t["cta_install"]),
             '</div></section>', '']

    # Documentation.
    docs = "".join('<li><a href="%s"><strong>%s</strong><span>%s</span></a></li>'
                   % (esc(BLOB + path), esc(title), rich(desc)) for path, title, desc in t["docs"])
    body += ['<section class="band alt" id="docs" aria-labelledby="h-docs"><div class="wrap">',
             '  <h2 id="h-docs">%s</h2>' % esc(t["docs_h2"]),
             '  <ul class="docs">%s</ul>' % docs,
             '</div></section>', '']

    # Support.
    body += ['<section class="wrap support" id="support" aria-labelledby="h-support">',
             '  <div><h2 id="h-support">%s</h2><p>%s</p></div>' % (esc(t["support_h2"]), rich(t["support_p"])),
             '  <div>',
             '    <div class="actions"><a class="btn" href="%s"><img src="%s" width="24" height="24" alt="">%s</a>'
             '<a href="%s">%s</a></div>' % (SUPPORT_BOBA, a("assets/boba.png"), esc(t["support_boba"]),
                                             SUPPORT_PAYPAL, esc(t["support_paypal"])),
             '    <p class="fine">%s</p>' % rich(t["support_note"]),
             '  </div>',
             '</section>']
    return body


def definitions(rows):
    return "".join("<div><dt>%s</dt><dd>%s</dd></div>" % (esc(h), rich(p)) for h, p in rows)


def esptool_html(t, fw, release):
    """Writing the release with esptool: the factory image for a new install,
    then the separate parts for an update that keeps the settings."""
    if not release:
        return '<p>%s</p>\n      <p class="fine">%s</p>' % (rich(t["esptool_p"]), rich(t["esptool_none"]))

    def files(parts):
        return '<ul class="files">%s</ul>' % "".join(
            '<li><a href="%s%s" download><code>%s</code></a> <small>0x%x</small></li>'
            % (fw, esc(p["path"]), esc(p["path"].rsplit("/", 1)[-1]), p["offset"]) for p in parts)

    def command(parts):
        cmd = " \\\n  ".join(["python -m esptool --chip esp32 write_flash"] +
                              ["0x%x %s" % (p["offset"], p["path"].rsplit("/", 1)[-1]) for p in parts])
        return "<pre><code>%s</code></pre>" % esc(cmd)

    one = [{"path": release["factory"], "offset": 0}]
    return ("<p>%s</p>\n      <p>%s</p>%s%s\n      <p>%s</p>%s%s"
            % (rich(t["esptool_p"]), rich(t["esptool_factory"]), files(one), command(one),
               rich(t["esptool_parts"]), files(release["parts"]), command(release["parts"])))


def install(t, release):
    """The install page's main: ESP Web Tools' button with the release's
    manifest, or, without a release, a notice."""
    up = "../" * (t["_dir"] + "install/").count("/")
    fw = up + "firmware/"
    body = ['<div class="wrap install">',
            '  <section class="install-head" aria-labelledby="h-install">',
            '    <h1 id="h-install">%s</h1>' % esc(t["inst_h1"]),
            '    <p class="lede">%s</p>' % rich(t["inst_lede"]),
            '  </section>',
            '  <section class="prepare" aria-labelledby="h-req">',
            '    <h2 id="h-req">%s</h2>' % esc(t["req_h2"]),
            '    <dl class="checklist">%s</dl>' % definitions(t["reqs"]),
            '  </section>']
    if release:
        v = release["version"]
        body += ['  <div id="flash" class="installer" data-installer>',
                 '    <esp-web-install-button manifest="%s">' % esc(fw + "manifest.json"),
                 '      <button slot="activate" class="btn" type="button">%s</button>' % esc(t["connect"]),
                 '      <p slot="unsupported" class="warn">%s</p>' % rich(t["unsupported"]),
                 '      <p slot="not-allowed" class="warn">%s</p>' % rich(t["not_allowed"]),
                 '    </esp-web-install-button>',
                 '    <p class="warn ewt-missing">%s</p>' % rich(t["ewt_missing"]),
                 '    <noscript><p class="warn">%s</p></noscript>' % rich(t["noscript"]),
                 '    <p class="fine">%s</p>' % rich(t["keep_p"]),
                 '  </div>']
        release_line = ('<p class="release">%s <span class="sep" aria-hidden="true">·</span> '
                        '<a href="%s/releases/tag/%s">%s</a> <span class="sep" aria-hidden="true">·</span> '
                        '<a href="%s/tree/%s">%s</a></p>'
                        % (rich(t["rel_latest"], version=v), REPO, esc(v), esc(t["rel_notes"]), REPO, esc(v),
                           rich(t["rel_source"], version=v)))
    else:
        body += ['  <div class="notice"><h2>%s</h2><p>%s</p></div>' % (esc(t["rel_none_h"]), rich(t["rel_none_p"]))]
        release_line = ""
    body += ['  <div class="after-card">',
             '    <details class="help" id="usb"><summary>%s</summary><dl class="reqs">%s</dl></details>'
             % (esc(t["usb_help"]), definitions(t["help_rows"]))]
    if release_line:
        body.append('    ' + release_line)
    after = "".join("<li>%s</li>" % rich(s) for s in t["after"])
    if t["dialog_lang"]:
        after += "<li>%s</li>" % rich(t["dialog_lang"])
    body += ['  </div>',
             '  <section class="band-s" aria-labelledby="h-after">',
             '    <h2 id="h-after">%s</h2>' % esc(t["after_h2"]),
             '    <ul class="ticks">%s</ul>' % after,
             '  </section>',
             '  <section class="band-s" aria-labelledby="h-adv">',
             '    <h2 id="h-adv">%s</h2>' % esc(t["adv_h2"]),
             '    <details class="build" id="esptool">',
             '      <summary><h3>%s</h3></summary>' % esc(t["esptool_h2"]),
             '      %s' % esptool_html(t, fw, release),
             '    </details>',
             '  </section>']
    if release:
        body.append('  <p class="fine credit">%s</p>'
                    % rich(t["ewt_credit"], version=EWT_VERSION, license=up + EWT_DIR + "/LICENSE"))
    body.append('</div>')
    return body


def render(release=None):
    text = json.loads(TEXT.read_text(encoding="utf-8"))
    langs = text["languages"]
    rows = scenes()
    pages = {}
    for code, info in langs.items():
        t = text[code]
        missing = sorted(set(text["en"]) - set(t))
        if missing:
            raise Error("i18n/site.json: %s lacks %s" % (code, ", ".join(missing)))
        t = dict(t, _dir=info["dir"])
        ui = json.loads((UI / ("%s.json" % info["ui"])).read_text(encoding="utf-8"))
        pages[info["dir"] + "index.html"] = frame(langs, code, t, "", t["title"], t["description"],
                                                  landing(code, t, ui, rows))
        ewt = []
        if release:
            up = "../" * (info["dir"] + "install/").count("/")
            ewt = ['<script type="module" src="%s%s/install-button.js"></script>' % (up, EWT_DIR)]
        pages[info["dir"] + "install/index.html"] = frame(langs, code, t, "install/", t["inst_title"], t["inst_desc"],
                                                          install(t, release), ewt)
    return pages


def load_release(out):
    """The release the install pages offer, from <out>/firmware/manifest.json
    (tools/release.py site), or None."""
    path = out / "firmware" / "manifest.json"
    if not path.is_file():
        return None
    manifest = json.loads(path.read_text(encoding="utf-8"))
    builds = manifest.get("builds") or []
    if len(builds) != 1 or builds[0].get("chipFamily") != "ESP32":
        raise Error("%s: expected one ESP32 build" % path)
    parts = builds[0]["parts"]
    for p in parts:
        if not (out / "firmware" / p["path"]).is_file():
            raise Error("%s: part missing: firmware/%s" % (path, p["path"]))
    # The factory image sits next to the app, the last part (tools/release.py).
    factory = parts[-1]["path"][:-len(".bin")] + "-factory.bin"
    if not (out / "firmware" / factory).is_file():
        raise Error("%s: factory image missing: firmware/%s" % (path, factory))
    return {"version": manifest["version"], "parts": parts, "factory": factory}


def download_pinned(name, version, url, integrity):
    """A pinned npm tarball from the registry, checked against its pinned integrity."""
    url = url % version
    print("build_site: downloading", url)
    req = urllib.request.Request(url, headers={"User-Agent": "build_site.py"})
    with urllib.request.urlopen(req, timeout=60) as r:
        data = r.read()
    algo, want = integrity.split("-", 1)
    if base64.b64encode(hashlib.new(algo, data).digest()).decode() != want:
        raise Error("%s %s: %s does not match the pinned integrity" % (name, version, algo))
    return data


def fetch_esp_web_tools(dest):
    """Unpack the pinned ESP Web Tools web bundle and licence into dest."""
    data = download_pinned("esp-web-tools", EWT_VERSION, EWT_URL, EWT_INTEGRITY)
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    count = 0
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for m in tar.getmembers():
            if m.name == "package/LICENSE":
                name = "LICENSE"
            elif m.name.startswith("package/dist/web/"):
                name = m.name[len("package/dist/web/"):]
            else:
                continue
            if not m.isfile() or not name or name.startswith("/") or ".." in name.split("/"):
                continue
            target = dest / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(tar.extractfile(m).read())
            count += 1
    if not (dest / "install-button.js").is_file() or not (dest / "LICENSE").is_file():
        raise Error("esp-web-tools %s: no dist/web/install-button.js or LICENSE in the package" % EWT_VERSION)
    (dest / "README.txt").write_text(
        "ESP Web Tools %s (https://github.com/esphome/esp-web-tools), unmodified:\n"
        "dist/web/ and LICENSE from the npm package esp-web-tools@%s.\n"
        "Licensed under the Apache License 2.0; see LICENSE.\n" % (EWT_VERSION, EWT_VERSION), "utf-8")
    print("build_site: unpacked esp-web-tools %s (%d files) into %s" % (EWT_VERSION, count, dest))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--check", action="store_true", help="fail if the pages in site/ are out of date")
    g.add_argument("--out", help="write a complete copy of the site here instead")
    ap.add_argument("--esp-web-tools", action="store_true",
                    help="also add the pinned ESP Web Tools to the copy (with --out)")
    a = ap.parse_args(argv)
    if a.esp_web_tools and not a.out:
        ap.error("--esp-web-tools needs --out: the bundle is never committed")
    try:
        # The committed pages never carry a release.
        release = load_release(Path(a.out)) if a.out else None
        pages = render(release)
    except (Error, OSError, ValueError, KeyError) as e:
        sys.exit("build_site: %s" % e)
    if a.check:
        stale = [p for p, s in pages.items()
                 if not (SITE / p).exists() or (SITE / p).read_text(encoding="utf-8") != s]
        if stale:
            sys.exit("build_site: out of date: %s; run python3 tools/build_site.py" % ", ".join(stale))
        print("build_site: %d pages up to date" % len(pages))
        return
    out = Path(a.out) if a.out else SITE
    if a.out:
        shutil.copytree(SITE, out, dirs_exist_ok=True, ignore=shutil.ignore_patterns(*NOT_DEPLOYED))
    for p, s in pages.items():
        dest = out / p
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(s, encoding="utf-8")
        print("build_site: %s" % dest.relative_to(out.parent if a.out else ROOT))
    if release:
        print("build_site: the install pages offer release %s" % release["version"])
    if a.esp_web_tools:
        try:
            fetch_esp_web_tools(out / EWT_DIR)
        except (Error, OSError, tarfile.TarError) as e:
            sys.exit("build_site: %s" % e)


if __name__ == "__main__":
    main()
