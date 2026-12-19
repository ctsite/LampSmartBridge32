#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A fake LampSmartBridge32 for working on the web UI without hardware.

    python3 tools/mock_server.py [--port 8090] [--scenario key=value,...]

Builds the page with tools/build_web.py, serves it, and answers the whole
HTTP API of docs/http-api.md with made-up data. Standard library only.

Every value here is fake: the network names, the lamp IDs, the
192.0.2.x (TEST-NET-1) addresses, the 02:00:00 MAC address and the
versions.

Hotspot or home network: a request to http://localhost:<port> counts as
coming from the setup hotspot, and one to http://127.0.0.1:<port> as coming
from the home network. The bridge reports 127.0.0.1:<port> as its home
address, so the "joined" screen's automatic move can be acted out in one
desktop browser. Override with via=hotspot or via=home.

What the fake lamps do:
- Pairing sends Pair for 12 seconds, round after round, then waits for the
  page to test and finish it.
- Listening hears an unknown app ID, a remote (decode-only) and the app a
  lamp already follows, a few seconds apart, plus undecoded adverts.
- In normal mode, the app changes the first lamp now and then, so its state
  shows "Set from the app".
- HomeKit, once on and showing its code, gets paired by a Home app 20
  seconds later. Its QR code only looks like one: it doesn't scan.

Scenarios pick the outcome of each action. Set them with --scenario, or
while running with GET /api/mock?key=value (from the address bar) or POST
/api/mock {"key": "value"}. GET /api/mock/reset starts over.
"""

import argparse
import json
import math
import os
import random
import re
import socket
import subprocess
import sys
import threading
import time
import base64
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit

# The shared language module; no bytecode cache in the source tree.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import i18n  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "web" / "dist"
I18N_SRC = i18n.I18N_DIR

SCENARIOS = {
    "mode": (["setup", "normal"], "start in setup mode or after setup"),
    "admin": (["unset", "set", "declined"], "admin password not decided yet, set (password: lampsmart), or declined"),
    "via": (["auto", "hotspot", "home"], "where requests come from; auto: by host name"),
    "wifi": (["ok", "wrong_password", "not_found", "no_ip"], "outcome of joining Wi-Fi"),
    "lamps": (["some", "none"], "lamps on the bridge in normal mode: three, or none (the empty list)"),
    "listen": (["hears", "quiet"], "listening hears the app and a remote, or only undecoded adverts"),
    "mqtt": (["ok", "error"], "MQTT connection result"),
    "upload": (["auto", "ok", "not_firmware", "wrong_chip", "wrong_build", "unsigned", "bad_signature",
                "upload_failed", "busy", "rollback"],
               "firmware upload; auto: by content (no 0xE9 first byte: not_firmware; the text CHIP-S3, BROKEN, "
               "UNSIGNED or ROLLBACK picks wrong_chip, upload_failed, unsigned or a rollback after the restart)"),
    "release": (["newer", "same", "failed", "offline"],
                "release check: a newer release, none newer, the release source can't be read, or no Wi-Fi"),
    "install": (["ok", "download_failed", "bad_signature", "not_newer", "rollback", "nosize"],
                "what installing the newer release comes to; nosize: a download without a percentage"),
    "sessions": (["drop", "keep"], "whether a restart ends login sessions"),
    "homekit": (["ok", "unpaired", "no_memory", "failed"],
                "HomeKit starts and a Home app pairs 20 s after the code shows; starts but nobody pairs; or can't start"),
}
DEFAULTS = {k: v[0][0] for k, v in SCENARIOS.items()}

ADMIN_PASSWORD = "lampsmart"
BRIDGE_ID = "7F3A"
HOSTNAME = "lampsmartbridge32-%s" % BRIDGE_ID.lower()
TOPIC_DEFAULT = "lampsmart_%s" % BRIDGE_ID.lower()
VERSION = "0.1.0"
UPLOADED = "0.1.1-dev"
RELEASE = "0.2.0"
RELEASE_NOTES = "0.2.0\n\n- Updates from the internet: check and install from the Firmware tab.\n- A second line of notes.\n"
OTA_SOURCE = "ctsite.github.io/LampSmartBridge32/firmware"
MAX_LAMPS = 16
MAX_FOLLOW = 4
PAIR_SECONDS = 12
PAIR_GAP = 0.6  # seconds between two codecs' Pair

# Pairing groups, in the order the page offers them, and what each can
# send. A remote's codec is only ever heard.
FAMILIES = [
    {"id": "lampsmart", "codecs": ["lampsmart_v3", "lampsmart_v2", "lampsmart_v1", "lampsmart_vi1"]},
    {"id": "zhiguang", "codecs": ["zhiguang_v2", "zhiguang_v1", "zhiguang_v0", "zhiguang2_v2"]},
    {"id": "zhijia", "codecs": ["zhijia_v2", "zhijia_v1", "zhijia_v0"]},
    {"id": "zhimei", "codecs": ["zhimei_v2", "zhimei_v1"]},
]
CODECS = [c for f in FAMILIES for c in f["codecs"]]
DECODE_ONLY = ["zhijia_vr1"]
NO_NIGHT = {"zhiguang_v0", "zhimei_v1"}
# The firmware's scenes (lsb_lamp.c): id, brightness, colour temperature
# as a place in the lamp's range (0 warmest, 100 coldest).
SCENES = [("bright", 100, 50), ("reading", 100, 80), ("daylight", 100, 100), ("cozy", 50, 10), ("movie", 15, 20)]
SCENE_NAMES = {"bright": "Bright", "reading": "Reading", "daylight": "Daylight", "cozy": "Cozy", "movie": "Movie"}


def scene_ct_k(lamp, pct):
    lo, hi = lamp["ct_min_k"], lamp["ct_max_k"]
    k = lo + ((hi - lo) * pct + 50) // 100
    return min(max((k + 25) // 50 * 50, lo), hi)


def scene_of(lamp):
    s = lamp["state"]
    if not s["on"] or s["night"]:
        return None
    for sid, bri, pct in SCENES:
        if s["brightness"] == bri and s["ct_k"] == scene_ct_k(lamp, pct):
            return sid
    return None

NETWORKS = [
    {"ssid": "Home Network", "rssi": -48, "level": 3, "secure": True},
    {"ssid": "Home Network IoT", "rssi": -55, "level": 3, "secure": True},
    {"ssid": "我家的網路", "rssi": -63, "level": 2, "secure": True},
    {"ssid": "ゲストWi-Fi", "rssi": -69, "level": 2, "secure": True},
    {"ssid": "A Very Long Network Name That Does Not Fit On One Line", "rssi": -74, "level": 1, "secure": True},
    {"ssid": "Open Network", "rssi": -80, "level": 1, "secure": False},
]

# What listening hears, by seconds since it started: (codec, id, index,
# op, cmd, rssi). The app's own ID 0x5E31A0 is one the first lamp follows.
APP_ID, NEW_APP_ID, REMOTE_ID = 0x5E31A0, 0x9D04E7, 0x4A21
HEARD_SCRIPT = [
    (2.5, ("zhiguang_v2", NEW_APP_ID, 1, "on", 0xA5, -48)),
    (4.0, ("zhiguang_v2", NEW_APP_ID, 1, "off", 0xA6, -49)),
    (5.5, ("zhijia_vr1", REMOTE_ID, 0, "brightness", 0xAD, -57)),
    (7.0, ("zhiguang_v2", NEW_APP_ID, 1, "on", 0xA5, -47)),
    (8.5, ("zhiguang_v2", APP_ID, 1, "ct", 0xAE, -61)),
    (10.0, ("zhijia_vr1", REMOTE_ID, 0, "off", 0xA6, -58)),
    (12.0, ("zhiguang_v2", NEW_APP_ID, 1, "other", 0xD9, -50)),
]
OPS = {"on", "off", "brightness", "ct", "cold_warm", "night", "pair", "unpair", "other"}


def now():
    return time.time()


def later(s, fn):
    t = threading.Timer(s, fn)
    t.daemon = True
    t.start()


def fake_qr(seed, n=25):
    """A QR-shaped module matrix (finder and timing patterns, made-up
    data), as /api/homekit sends it: base64, rows padded to whole bytes."""
    rnd = random.Random(seed)
    m = [[rnd.random() < 0.5 for _ in range(n)] for _ in range(n)]
    for oy, ox in ((0, 0), (0, n - 7), (n - 7, 0)):
        for y in range(-1, 8):
            for x in range(-1, 8):
                if 0 <= oy + y < n and 0 <= ox + x < n:
                    ring = max(abs(y - 3), abs(x - 3))
                    m[oy + y][ox + x] = ring in (0, 1, 3)
    for i in range(8, n - 8):
        m[6][i] = m[i][6] = i % 2 == 0
    out = bytearray()
    for row in m:
        for b in range(0, n, 8):
            byte = 0
            for i, on in enumerate(row[b:b + 8]):
                byte |= on << (7 - i)
            out.append(byte)
    return {"size": n, "modules": base64.b64encode(bytes(out)).decode()}


def new_hk_code():
    d = "%08d" % random.randint(0, 99999999)
    return "%s-%s-%s" % (d[:3], d[3:5], d[5:])


def slug(name, fallback):
    s = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")[:32]
    return s or fallback


class Bridge:
    """The fake bridge's whole state. One lock guards it."""

    def __init__(self, scenario, port):
        self.sc = dict(scenario)
        self.port = port
        self.lock = threading.RLock()
        self.down_until = 0
        self.reset()

    # ---- state -----------------------------------------------------------

    def reset(self):
        sc = self.sc
        normal = sc["mode"] == "normal"
        self.mode = sc["mode"]
        self.admin = sc["admin"]
        self.admin_password = ADMIN_PASSWORD if self.admin == "set" else None
        self.sessions = {}
        self.failed_logins = 0
        self.lang = None
        self.started = now()
        self.reset_reason = "power_on"
        self.version, self.slot = VERSION, "ota_0"
        self.ota = {"phase": "idle", "pct": None, "error": None, "version": None}
        self.hostname = HOSTNAME
        self.scan = {"scanning": False, "networks": []}
        self.wifi = {"phase": "idle", "error": None, "ssid": None, "ip": None, "hostname": HOSTNAME}
        self.joined_at = 0
        self.net_ssid = None
        # A page on the home network means the bridge already joined it.
        if normal or sc["via"] == "home":
            self.wifi.update(phase="joined", ssid="Home Network", ip=self.home_ip())
            self.net_ssid = "Home Network"
            self.joined_at = now() - (3600 if normal else 60)
        self.mqtt = {"enabled": normal, "host": "192.0.2.10", "port": 1883, "user": "mock", "password_set": True,
                     "topic": None, "telemetry_s": 60, "ha_discovery": True,
                     "state": "connected" if normal else "off", "error": None}
        self.ble = {"sent": 0, "heard": 0, "decoded": 0}
        # HomeKit: on and paired twice after setup, off during it.
        self.hk = {"enabled": normal, "running": normal, "error": None, "paired": normal,
                   "controllers": 2 if normal else 0, "code": new_hk_code(), "pair_at": None}
        self.next_uid = 1
        self.lamps = []
        if normal and sc["lamps"] == "some":
            a = self.add_lamp("Living room", "zhiguang_v2", 0xC81A2B, 1)
            a["follow"] = [{"codec": "zhiguang_v2", "id": APP_ID, "index": 1}]
            a["state"].update(on=True, brightness=80, ct_k=4000, source="bridge", set_at=now() - 12)
            b = self.add_lamp("臥室", "zhiguang_v2", 0xC81A2B, 2)
            b["state"].update(on=False, brightness=35, ct_k=3000, source="app", set_at=now() - 190)
            self.add_lamp("書斎のライト", "zhimei_v2", 0x1F2E, 1)
        self.pairing = None
        self.listen = None
        self.seq = 0
        self.logs = []
        self.log("I", "boot", "LampSmartBridge32 %s (mock), ESP32, restart reason: power_on" % self.version)
        if normal:
            self.log("I", "wifi", "got IP %s, RSSI -58 dBm" % self.home_ip())
            self.log("I", "mqtt", "connected to 192.0.2.10:1883")
            self.log("I", "ble", "listening for lamp apps and remotes")
            self.log("W", "ble", "advert queue full, dropped 1 command")
        else:
            self.log("I", "wifi", "setup hotspot up, its name ends in %s" % BRIDGE_ID)

    def home_ip(self):
        return "127.0.0.1:%d" % self.port

    def topic(self):
        return self.mqtt["topic"] or TOPIC_DEFAULT

    def log(self, lv, tag, msg):
        with self.lock:
            self.seq += 1
            line = {"seq": self.seq, "t": time.strftime("%H:%M:%S"), "lv": lv, "tag": tag, "msg": msg}
            self.logs.append(line)
            del self.logs[:-400]

    # ---- lamps ---------------------------------------------------------------

    def add_lamp(self, name, codec, lid=None, index=1):
        uid = "l%d" % self.next_uid
        self.next_uid += 1
        taken = {x["topic"] for x in self.lamps}
        topic = slug(name, uid)
        if topic in taken:
            topic = "%s_%s" % (topic, uid)
        lamp = {"uid": uid, "name": name, "codec": codec,
                "id": random.randint(0x100000, 0xFFFFFF) if lid is None else lid, "index": index,
                "ct_min_k": 2700, "ct_max_k": 6500, "tx_ms": 600, "topic": topic, "follow": [],
                "state": {"on": False, "brightness": 100, "ct_k": 4000, "night": False, "source": None, "set_at": None}}
        self.lamps.append(lamp)
        return lamp

    def lamp(self, uid):
        for x in self.lamps:
            if x["uid"] == uid:
                return x
        return None

    def view(self, lamp):
        s = lamp["state"]
        st = {k: s[k] for k in ("on", "brightness", "ct_k", "night", "source")}
        st["scene"] = scene_of(lamp)
        st["age_s"] = int(now() - s["set_at"]) if s["source"] else None
        out = {k: lamp[k] for k in ("uid", "name", "codec", "id", "index", "ct_min_k", "ct_max_k", "tx_ms", "topic")}
        out["follow"] = [dict(f) for f in lamp["follow"]]
        out["state"] = st
        return out

    def lamp_for(self, codec, lid, index):
        """The lamp a heard command controls: its own ID or one it follows."""
        for x in self.lamps:
            if (x["codec"], x["id"], x["index"]) == (codec, lid, index):
                return x
            for f in x["follow"]:
                if (f["codec"], f["id"], f["index"]) == (codec, lid, index):
                    return x
        return None

    def heard_command(self, codec, lid, index, op):
        """A heard command moves the matching lamp's assumed state."""
        x = self.lamp_for(codec, lid, index)
        if not x:
            return None
        s = x["state"]
        src = "remote" if codec in DECODE_ONLY else "app"
        if op == "on":
            s["on"] = True
        elif op == "off":
            s["on"] = False
        elif op == "brightness":
            s.update(on=True, night=False, brightness=random.choice([20, 45, 70, 100]))
        elif op == "ct":
            s.update(on=True, night=False, ct_k=random.choice([2700, 3500, 4500, 6000]))
        elif op == "night":
            s.update(on=True, night=True)
        else:
            return x
        s.update(source=src, set_at=now())
        self.log("I", "lamp", "%s: %s from the %s" % (x["topic"], op, src))
        return x

    # ---- pairing -----------------------------------------------------------------

    def pairing_view(self):
        p = self.pairing
        if not p:
            return {"phase": "idle", "family": None, "id": None, "index": None, "codecs": [], "remaining_s": 0, "rounds": 0}
        el = now() - p["started"]
        sending = el < p["seconds"]
        per_round = PAIR_GAP * len(p["codecs"])
        rounds = min(int(el / per_round) + 1, int(p["seconds"] / per_round) + 1)
        return {"phase": "sending" if sending else "sent", "family": p["family"], "id": p["id"], "index": p["index"],
                "codecs": list(p["codecs"]), "remaining_s": max(0, math.ceil(p["seconds"] - el)), "rounds": rounds}

    # ---- listening ----------------------------------------------------------------

    def listen_tick(self):
        """Plays the listening script and stops listening when time is up."""
        ls = self.listen
        if not ls or not ls["running"]:
            return
        el = now() - ls["started"]
        if el >= ls["seconds"]:
            ls["running"] = False
            self.log("I", "ble", "listening stopped: %d decoded, %d other" % (len(ls["heard"]), len(ls["raw"])))
            return
        if self.sc["listen"] == "hears":
            while ls["next"] < len(HEARD_SCRIPT) and HEARD_SCRIPT[ls["next"]][0] <= el:
                self.hear(*HEARD_SCRIPT[ls["next"]][1])
                ls["next"] += 1
            # After the script, the app keeps being pressed now and then.
            if ls["next"] >= len(HEARD_SCRIPT) and random.random() < 0.15:
                self.hear(*random.choice(HEARD_SCRIPT)[1])
        if el > 1.5 and random.random() < 0.5 and len(ls["raw"]) < 20:
            self.hear_raw()

    def hear(self, codec, lid, index, op, cmd, rssi):
        ls = self.listen
        key = (codec, lid, index)
        e = ls["heard"].get(key)
        if not e:
            e = ls["heard"][key] = {"codec": codec, "encodable": codec in CODECS, "id": lid, "index": index, "count": 0}
        e.update(last_op=op, cmd=cmd, rssi=rssi + random.randint(-2, 2), last=now())
        e["count"] += 1
        self.ble["heard"] += 1
        self.ble["decoded"] += 1
        self.heard_command(codec, lid, index, op)

    def hear_raw(self):
        raw = self.listen["raw"]
        pool = ["02011a0bff4c000906130ac0a80135", "0201061aff0600010920021b7c2a9e3f48d1e0b6c2a5197f3e4d0a6b",
                "02010611079ecadc240ee5a9e093f3a3b50100406e", "1eff060001092202c1f7a3d0b98e1f2c4d5e6f708192a3b4c5d6e7",
                "0bff7500420401807a0c3f", "0201021107fc9ddd38c6b8e0b40d9a3b2e1f0001"]
        data = random.choice(pool)
        e = raw.get(data)
        if not e:
            addr = ":".join("%02X" % random.randint(0, 255) for _ in range(6))
            e = raw[data] = {"addr": addr, "rssi": random.randint(-69, -45), "count": 0, "data": data}
        e["count"] += 1
        e["last"] = now()
        self.ble["heard"] += 1

    def listen_view(self):
        ls = self.listen
        if not ls:
            return {"running": False, "remaining_s": 0, "heard": [], "raw": []}
        t = now()
        heard = sorted(ls["heard"].values(), key=lambda e: -e["last"])
        out = []
        for e in heard:
            x = self.lamp_for(e["codec"], e["id"], e["index"])
            out.append({"codec": e["codec"], "encodable": e["encodable"], "id": e["id"], "index": e["index"],
                        "last_op": e["last_op"], "cmd": e["cmd"], "count": e["count"], "rssi": e["rssi"],
                        "age_s": int(t - e["last"]), "lamp_uid": x["uid"] if x else None})
        raw = sorted(ls["raw"].values(), key=lambda e: e["rssi"], reverse=True)[:20]
        return {"running": ls["running"], "remaining_s": max(0, math.ceil(ls["seconds"] - (t - ls["started"]))) if ls["running"] else 0,
                "heard": out, "raw": [{"addr": e["addr"], "rssi": e["rssi"], "count": e["count"],
                                       "age_s": int(t - e["last"]), "data": e["data"]} for e in raw]}

    # ---- bridge ------------------------------------------------------------------

    def info(self, via, session):
        return {
            "product": "LampSmartBridge32", "version": self.version, "bridge_id": BRIDGE_ID, "hostname": self.hostname,
            "mode": self.mode, "admin": self.admin, "session": session, "via": via, "lang": self.lang,
            "families": [dict(f, codecs=list(f["codecs"])) for f in FAMILIES], "codecs": list(CODECS),
            "scenes": [{"id": i, "name": SCENE_NAMES[i], "brightness": b, "ct_pct": c} for i, b, c in SCENES],
        }

    def bridge_view(self):
        joined = self.net_ssid is not None
        m = self.mqtt
        return {
            "version": self.version, "idf": "v5.5.5", "build_time": "2026-12-18 21:04:17", "chip": "ESP32", "cores": 2,
            "flash_mb": 4, "psram": False, "heap_free": 151552 - random.randint(0, 4096), "heap_min": 118784,
            "uptime_s": int(now() - self.started), "reset_reason": self.reset_reason,
            "wifi": {"ssid": self.net_ssid, "rssi": -58 - random.randint(0, 3) if joined else None, "channel": 6 if joined else None,
                     "ip": self.home_ip() if joined else None, "mac": "02:00:00:12:7F:3A", "hostname": self.hostname},
            "mqtt": {"state": m["state"] if m["enabled"] else "off", "error": m["error"]},
            "ble": dict(self.ble), "lamps": len(self.lamps),
            "homekit": {k: self.hk[k] for k in ("enabled", "running", "paired", "controllers", "error")},
        }

    # ---- HomeKit ---------------------------------------------------------------

    def hk_start(self):
        """Starts HomeKit if it is on, as at boot or when turned on."""
        hk, outcome = self.hk, self.sc["homekit"]
        if not hk["enabled"] or hk["running"]:
            return
        if outcome in ("no_memory", "failed"):
            hk.update(running=False, error=outcome)
            self.log("E", "hap", "HomeKit didn't start: %s" % outcome.replace("_", " "))
        else:
            hk.update(running=True, error=None, pair_at=None)
            self.log("I", "hap", "HomeKit running, %s" % ("paired" if hk["paired"] else "waiting for pairing"))

    def hk_view(self):
        hk = self.hk
        out = {"enabled": hk["enabled"], "running": hk["running"], "error": hk["error"],
               "paired": hk["paired"], "controllers": hk["controllers"]}
        if hk["running"]:
            out.update(code=hk["code"], setup_uri="X-HM://0023ISYW" + hk["code"].replace("-", "")[:4],
                       qr=fake_qr(hk["code"]))
        return out

    def finish(self):
        self.mode = "normal"
        self.log("I", "http", "setup finished")
        self.log("I", "wifi", "setup hotspot turns off in 300 s")

    # ---- simulated restarts -------------------------------------------------

    def restart(self, reason, then=None, down_s=4):
        """Goes away for a few seconds like a real restart, then comes back.
        The log lives in RAM, so it starts over."""
        def run():
            time.sleep(0.5)
            with self.lock:
                self.down_until = now() + down_s
            time.sleep(down_s)
            with self.lock:
                if self.sc["sessions"] == "drop":
                    self.sessions = {}
                self.started = now()
                self.reset_reason = reason
                self.pairing = None
                self.listen = None
                self.seq = 0
                self.logs = []
                self.hk["running"] = False
                if then:
                    then()
                self.log("I", "boot", "LampSmartBridge32 %s (mock), ESP32, restart reason: %s" % (self.version, reason))
                self.hk_start()
        threading.Thread(target=run, daemon=True).start()

    def is_down(self):
        return now() < self.down_until

    # ---- background activity ---------------------------------------------------

    def ticker(self):
        n = 0
        while True:
            time.sleep(0.5)
            n += 1
            if self.is_down():
                continue
            with self.lock:
                self.listen_tick()
                p = self.pairing
                if p and not p.get("logged_end") and now() - p["started"] >= p["seconds"]:
                    p["logged_end"] = True
                    self.log("I", "ble", "pairing: sent Pair for %d s, waiting for a test" % p["seconds"])
                # The app changes the first lamp now and then.
                if self.mode == "normal" and self.lamps and n % 80 == 0:
                    self.heard_command("zhiguang_v2", APP_ID, 1, random.choice(["brightness", "ct", "on"]))
                    self.ble["heard"] += 1
                    self.ble["decoded"] += 1
                hk = self.hk
                if (hk["running"] and not hk["paired"] and hk["pair_at"] and now() >= hk["pair_at"]
                        and self.sc["homekit"] == "ok"):
                    hk.update(paired=True, controllers=1, pair_at=None)
                    self.log("I", "hap", "paired with a controller")
                if n % 60 == 0:
                    self.log("I", "mqtt", "tele STATE sent") if self.mqtt["state"] == "connected" else None


HOST_RE = re.compile(r"^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$")
TOPIC_RE = re.compile(r"^[A-Za-z0-9_-]{1,32}$")


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "LampSmartBridge32-mock"
    sys_version = ""

    def log_message(self, fmt, *args):
        if self.server.verbose:
            sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

    @property
    def b(self):
        return self.server.bridge

    # ---- plumbing ----------------------------------------------------------

    def via(self):
        v = self.b.sc["via"]
        if v != "auto":
            return v
        host = (self.headers.get("Host") or "").split(":")[0]
        return "hotspot" if host == "localhost" else "home"

    def cookie(self):
        for part in (self.headers.get("Cookie") or "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == "lsb_session" and v in self.b.sessions:
                self.b.sessions[v] = now()
                return v
        return None

    def session(self):
        """Signed in: a session cookie, or a bridge whose password was declined."""
        return self.b.admin == "declined" or self.cookie() is not None

    def json_body(self):
        try:
            d = json.loads(self._body or b"{}")
        except ValueError:
            return None
        return d if isinstance(d, dict) else None

    def send(self, code, data=None, ctype="application/json", headers=None):
        if isinstance(data, (dict, list)):
            raw = json.dumps(data, ensure_ascii=False).encode("utf-8")
        elif isinstance(data, str):
            raw = data.encode("utf-8")
        else:
            raw = data or b""
        self.send_response(code)
        self.send_header("Content-Type", ctype + ("; charset=utf-8" if ctype.startswith(("application/json", "text/")) else ""))
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(raw)

    def err(self, code, error, **extra):
        d = {"error": error}
        d.update(extra)
        self.send(code, d)

    def page(self):
        self.server.rebuild_if_changed()
        raw = (DIST / "index.html.gz").read_bytes()
        self.send(200, raw, "text/html", {"Content-Encoding": "gzip"})

    # ---- dispatch ----------------------------------------------------------

    def do_HEAD(self):
        self.route("GET")

    def do_GET(self):
        self.route("GET")

    def do_POST(self):
        self.route("POST")

    def do_PUT(self):
        self.route("PUT")

    def do_DELETE(self):
        self.route("DELETE")

    def do_OPTIONS(self):
        self.send(204, b"", headers={"Access-Control-Allow-Origin": "*"})

    # (method, path pattern, handler, access). Access, as in docs/http-api.md:
    #   open     anyone
    #   wifi     open during setup; a session after it
    #   lang     open during setup; a session after it (PUT /api/lang)
    #   home     no session needed, but not from the setup hotspot
    #   session  a session; from the setup hotspot during setup, home_network_only
    ROUTES = [
        ("GET", r"/api/info", "get_info", "open"),
        ("GET", r"/api/reach", "get_reach", "open"),
        ("GET", r"/api/lang", "get_lang", "open"),
        ("PUT", r"/api/lang", "put_lang", "lang"),
        ("POST", r"/api/wifi/scan", "post_wifi_scan", "wifi"),
        ("GET", r"/api/wifi/scan", "get_wifi_scan", "wifi"),
        ("POST", r"/api/wifi/connect", "post_wifi_connect", "wifi"),
        ("GET", r"/api/wifi/status", "get_wifi_status", "wifi"),
        ("POST", r"/api/setup/finish", "post_setup_finish", "session"),
        ("POST", r"/api/admin/password", "post_admin_password", "home"),
        ("DELETE", r"/api/admin/password", "delete_admin_password", "session"),
        ("POST", r"/api/admin/decline", "post_admin_decline", "home"),
        ("POST", r"/api/login", "post_login", "open"),
        ("POST", r"/api/logout", "post_logout", "open"),
        ("GET", r"/api/lamps", "get_lamps", "session"),
        ("POST", r"/api/lamps", "post_lamps", "session"),
        ("PUT", r"/api/lamps/([^/]+)", "put_lamp", "session"),
        ("DELETE", r"/api/lamps/([^/]+)", "delete_lamp", "session"),
        ("POST", r"/api/lamps/([^/]+)/follow", "post_lamp_follow", "session"),
        ("POST", r"/api/lamps/([^/]+)/command", "post_lamp_command", "session"),
        ("POST", r"/api/lamps/([^/]+)/(pair|unpair|blink)", "post_lamp_send", "session"),
        ("POST", r"/api/pairing", "post_pairing", "session"),
        ("GET", r"/api/pairing", "get_pairing", "session"),
        ("DELETE", r"/api/pairing", "delete_pairing", "session"),
        ("POST", r"/api/pairing/test", "post_pairing_test", "session"),
        ("POST", r"/api/pairing/finish", "post_pairing_finish", "session"),
        ("POST", r"/api/listen", "post_listen", "session"),
        ("GET", r"/api/listen", "get_listen", "session"),
        ("DELETE", r"/api/listen", "delete_listen", "session"),
        ("GET", r"/api/bridge", "get_bridge", "session"),
        ("PUT", r"/api/network", "put_network", "session"),
        ("GET", r"/api/logs", "get_logs", "session"),
        ("POST", r"/api/restart", "post_restart", "session"),
        ("POST", r"/api/factory-reset", "post_factory_reset", "session"),
        ("GET", r"/api/mqtt", "get_mqtt", "session"),
        ("PUT", r"/api/mqtt", "put_mqtt", "session"),
        ("GET", r"/api/homekit", "get_homekit", "session"),
        ("PUT", r"/api/homekit", "put_homekit", "session"),
        ("DELETE", r"/api/homekit/pairings", "delete_homekit_pairings", "session"),
        ("GET", r"/api/firmware", "get_firmware", "session"),
        ("POST", r"/api/firmware/check", "post_firmware_check", "session"),
        ("POST", r"/api/firmware/install", "post_firmware_install", "session"),
        ("POST", r"/api/firmware/upload", "post_firmware_upload", "session"),
    ]

    def route(self, method):
        url = urlsplit(self.path)
        path = url.path
        n = int(self.headers.get("Content-Length") or 0)
        # Read once here, so an early error answer never leaves the body in
        # the connection for the next request to trip over.
        self._body = self.rfile.read(n) if n > 0 else b""
        if self.b.is_down() and not path.startswith("/api/mock"):
            # Act like a bridge that is restarting: no answer at all.
            self.close_connection = True
            try:
                self.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            return
        if not path.startswith("/api/"):
            return self.page()
        if path.startswith("/api/mock"):
            return self.mock(method, path, url.query)
        if method != "GET" and self.headers.get("X-LampSmart") != "1":
            return self.err(403, "csrf")
        known = False
        for m, pattern, name, access in self.ROUTES:
            match = re.fullmatch(pattern, path)
            if not match:
                continue
            known = True
            if m != method:
                continue
            with self.b.lock:
                if self.allowed(access):
                    getattr(self, name)(*[unquote(g) for g in match.groups()], query=parse_qs(url.query))
            return
        self.err(405 if known else 404, "method_not_allowed" if known else "not_found")

    def allowed(self, access):
        b, via = self.b, self.via()
        if access == "open":
            return True
        if access in ("wifi", "lang") and b.mode == "setup":
            return True
        if access == "home":
            if via == "hotspot":
                self.err(403, "home_network_only")
                return False
            return True
        if access == "session" and b.mode == "setup" and via == "hotspot":
            self.err(403, "home_network_only")
            return False
        if not self.session():
            self.err(401, "login_required")
            return False
        return True

    # ---- mock control --------------------------------------------------------

    def mock(self, method, path, query):
        b = self.b
        if path == "/api/mock/reset":
            with b.lock:
                b.reset()
            return self.send(200, {"scenario": b.sc, "reset": True})
        changes = {}
        if method == "GET":
            changes = {k: v[-1] for k, v in parse_qs(query).items()}
        elif method == "POST":
            changes = self.json_body() or {}
        bad = {k: v for k, v in changes.items() if k not in SCENARIOS or v not in SCENARIOS[k][0]}
        if bad:
            return self.send(400, {"error": "bad_scenario", "bad": bad,
                                   "choices": {k: v[0] for k, v in SCENARIOS.items()}})
        with b.lock:
            b.sc.update(changes)
            if {"mode", "admin", "lamps"} & set(changes):
                b.reset()
        print("mock: scenario %s" % fmt_scenario(b.sc))
        return self.send(200, {"scenario": b.sc, "choices": {k: v[0] for k, v in SCENARIOS.items()}})

    # ---- common ---------------------------------------------------------------

    def get_info(self, query):
        self.send(200, self.b.info(self.via(), self.session()))

    def get_reach(self, query):
        b, via = self.b, self.via()
        # Pretend the phone needs a few seconds to switch networks.
        if via == "home" and b.mode == "setup" and now() - b.joined_at < 6:
            via = "hotspot"
        self.send(200, {"via": via}, headers={"Access-Control-Allow-Origin": "*"})

    def get_lang(self, query):
        self.send(200, {"lang": self.b.lang})

    def put_lang(self, query):
        d = self.json_body()
        # Any well-formed tag, as the firmware stores it.
        lang = d.get("lang", 0) if d is not None else 0
        if not (lang is None or (isinstance(lang, str) and i18n.CODE_RE.match(lang) and len(lang) <= i18n.CODE_MAX)):
            return self.err(400, "bad_request")
        self.b.lang = lang
        self.send(200, {"lang": lang})

    # ---- Wi-Fi ---------------------------------------------------------------------

    def post_wifi_scan(self, query):
        b = self.b
        b.scan["scanning"] = True

        def done():
            with b.lock:
                b.scan = {"scanning": False, "networks": [dict(n, rssi=n["rssi"] - random.randint(0, 3)) for n in NETWORKS]}
        later(1.6, done)
        self.send(202, {})

    def get_wifi_scan(self, query):
        self.send(200, self.b.scan)

    def post_wifi_connect(self, query):
        d = self.json_body()
        if not d or not isinstance(d.get("ssid"), str) or not d["ssid"] or not isinstance(d.get("password", ""), str):
            return self.err(400, "bad_request")
        b, outcome = self.b, self.b.sc["wifi"]
        change = b.mode == "normal"
        if change:
            # Change Network: the bridge leaves its network for a few
            # seconds; the password "wrongpass" fails, anything else joins.
            outcome = "wrong_password" if d.get("password") == "wrongpass" else "ok"
            b.down_until = now() + 3
        b.wifi = {"phase": "joining", "error": None, "ssid": d["ssid"], "ip": None, "hostname": b.hostname}
        b.log("I", "wifi", "joining %s" % d["ssid"])

        def step1():
            with b.lock:
                if outcome in ("wrong_password", "not_found"):
                    b.wifi.update(phase="failed", error=outcome)
                    b.log("W", "wifi", "join failed: %s" % outcome)
                else:
                    later(1.4, step2)

        def step2():
            with b.lock:
                if outcome == "no_ip":
                    b.wifi.update(phase="failed", error="no_ip")
                    b.log("W", "wifi", "no DHCP lease after 30 s")
                else:
                    b.wifi.update(phase="joined", ip=b.home_ip())
                    b.joined_at = now()
                    b.net_ssid = b.wifi["ssid"]
                    b.log("I", "wifi", "got IP %s, RSSI -58 dBm" % b.home_ip())
        later(1.8, step1)
        self.send(202, {})

    def get_wifi_status(self, query):
        self.send(200, self.b.wifi)

    def post_setup_finish(self, query):
        b = self.b
        if b.admin == "unset":
            return self.err(409, "no_password")
        if b.mode == "setup":
            b.finish()
        self.send(200, {})

    # ---- admin -----------------------------------------------------------------

    def new_session(self):
        sid = base64.urlsafe_b64encode(os.urandom(18)).decode()
        b = self.b
        b.sessions[sid] = now()
        while len(b.sessions) > 4:
            del b.sessions[min(b.sessions, key=b.sessions.get)]
        return {"Set-Cookie": "lsb_session=%s; HttpOnly; SameSite=Strict; Path=/" % sid}

    def post_admin_password(self, query):
        b, d = self.b, self.json_body() or {}
        if b.admin == "set":
            return self.err(409, "password_set")
        pw = d.get("password")
        if not isinstance(pw, str) or len(pw) < 8 or len(pw.encode()) > 64:
            return self.err(400, "bad_request")
        b.admin, b.admin_password = "set", pw
        b.log("I", "http", "admin password set")
        self.send(200, {}, headers=self.new_session())

    def post_admin_decline(self, query):
        b = self.b
        if b.admin == "set":
            return self.err(409, "password_set")
        b.admin = "declined"
        b.log("W", "http", "admin password declined: the home network is trusted")
        self.send(200, {})

    def delete_admin_password(self, query):
        b = self.b
        if b.admin != "set":
            return self.err(409, "no_password")
        if not self.check_password(self.json_body() or {}):
            return
        b.admin, b.admin_password = "declined", None
        b.sessions.clear()
        b.log("W", "http", "admin password removed")
        self.send(200, {})

    def check_password(self, d):
        """The admin password, counted toward the sign-in limit."""
        b = self.b
        if b.failed_logins >= 5:
            self.err(429, "too_many_attempts", retry_s=30)
            return False
        if b.admin_password is None or d.get("password") != b.admin_password:
            b.failed_logins += 1
            if b.failed_logins >= 5:
                later(30, lambda: setattr(b, "failed_logins", 0))
            b.log("W", "http", "wrong admin password")
            self.err(403, "wrong_password")
            return False
        b.failed_logins = 0
        return True

    def post_login(self, query):
        if self.check_password(self.json_body() or {}):
            self.send(200, {}, headers=self.new_session())

    def post_logout(self, query):
        sid = self.cookie()
        if sid:
            self.b.sessions.pop(sid, None)
        self.send(200, {}, headers={"Set-Cookie": "lsb_session=; Max-Age=0; Path=/"})

    # ---- lamps ----------------------------------------------------------------------

    def get_lamps(self, query):
        b = self.b
        self.send(200, {"lamps": [b.view(x) for x in b.lamps], "max": MAX_LAMPS})

    def check_name(self, name):
        return isinstance(name, str) and name.strip() and len(name.encode("utf-8")) <= 64

    def post_lamps(self, query):
        b, d = self.b, self.json_body()
        if d is None or not self.check_name(d.get("name")):
            return self.err(400, "bad_request")
        if d.get("codec") not in CODECS:
            return self.err(400, "bad_codec")
        lid, index = d.get("id"), d.get("index", 1)
        if lid is not None and not (is_int(lid) and 0 <= lid <= 0xFFFFFFFF) or not (is_int(index) and 0 <= index <= 255):
            return self.err(400, "bad_request")
        if len(b.lamps) >= MAX_LAMPS:
            return self.err(409, "lamp_limit")
        x = b.add_lamp(d["name"].strip(), d["codec"], lid, index)
        b.log("I", "lamp", "added %s (%s, ID 0x%X, group %d)" % (x["topic"], x["codec"], x["id"], x["index"]))
        self.send(201, b.view(x))

    def put_lamp(self, uid, query):
        b, d = self.b, self.json_body()
        x = b.lamp(uid)
        if not x:
            return self.err(404, "not_found")
        if d is None:
            return self.err(400, "bad_request")
        if "name" in d and not self.check_name(d["name"]):
            return self.err(400, "bad_request")
        if "codec" in d and d["codec"] not in CODECS:
            return self.err(400, "bad_codec")
        if "id" in d and not (is_int(d["id"]) and 0 <= d["id"] <= 0xFFFFFFFF):
            return self.err(400, "bad_request")
        if "index" in d and not (is_int(d["index"]) and 0 <= d["index"] <= 255):
            return self.err(400, "bad_request")
        lo, hi = d.get("ct_min_k", x["ct_min_k"]), d.get("ct_max_k", x["ct_max_k"])
        if not (is_int(lo) and is_int(hi) and 1500 <= lo < hi <= 9000):
            return self.err(400, "bad_request")
        if "tx_ms" in d and not (is_int(d["tx_ms"]) and 200 <= d["tx_ms"] <= 3000):
            return self.err(400, "bad_request")
        if "follow" in d:
            f = d["follow"]
            if not isinstance(f, list) or len(f) > MAX_FOLLOW or not all(self.sender_ok(s) for s in f):
                return self.err(400, "bad_request")
        for k in ("codec", "id", "index", "ct_min_k", "ct_max_k", "tx_ms"):
            if k in d:
                x[k] = d[k]
        if "name" in d:
            x["name"] = d["name"].strip()
        if "follow" in d:
            x["follow"] = [{"codec": s["codec"], "id": s["id"], "index": s["index"]} for s in d["follow"]]
        s = x["state"]
        s["ct_k"] = min(max(s["ct_k"], x["ct_min_k"]), x["ct_max_k"])
        b.log("I", "lamp", "%s: settings saved (%s)" % (x["topic"], ", ".join(sorted(d))))
        self.send(200, b.view(x))

    def sender_ok(self, s):
        return (isinstance(s, dict) and s.get("codec") in CODECS + DECODE_ONLY and is_int(s.get("id"))
                and 0 <= s["id"] <= 0xFFFFFFFF and is_int(s.get("index")) and 0 <= s["index"] <= 255)

    def delete_lamp(self, uid, query):
        b = self.b
        x = b.lamp(uid)
        if not x:
            return self.err(404, "not_found")
        b.lamps.remove(x)
        b.log("I", "lamp", "deleted %s" % x["topic"])
        self.send(200, {})

    def post_lamp_follow(self, uid, query):
        b, d = self.b, self.json_body()
        x = b.lamp(uid)
        if not x:
            return self.err(404, "not_found")
        if not self.sender_ok(d):
            return self.err(400, "bad_request")
        s = {"codec": d["codec"], "id": d["id"], "index": d["index"]}
        if s not in x["follow"]:
            if len(x["follow"]) >= MAX_FOLLOW:
                return self.err(409, "follow_limit")
            x["follow"].append(s)
            b.log("I", "lamp", "%s follows %s ID 0x%X group %d" % (x["topic"], s["codec"], s["id"], s["index"]))
        self.send(200, b.view(x))

    def post_lamp_command(self, uid, query):
        b, d = self.b, self.json_body()
        x = b.lamp(uid)
        if not x:
            return self.err(404, "not_found")
        if not d or set(d) - {"on", "brightness", "ct_k", "night", "scene"}:
            return self.err(400, "bad_request")
        if "scene" in d:
            # Alone: it sets power, brightness and colour temperature itself.
            sc = [e for e in SCENES if isinstance(d["scene"], str) and e[0] == d["scene"].lower()]
            if len(d) != 1 or not sc:
                return self.err(400, "bad_request")
            d = {"on": True, "brightness": sc[0][1], "ct_k": scene_ct_k(x, sc[0][2])}
        if "on" in d and not isinstance(d["on"], bool):
            return self.err(400, "bad_request")
        if "brightness" in d and not (is_int(d["brightness"]) and 1 <= d["brightness"] <= 100):
            return self.err(400, "bad_request")
        if "ct_k" in d and not is_int(d["ct_k"]):
            return self.err(400, "bad_request")
        if "night" in d and d["night"] is not True:
            return self.err(400, "bad_request")
        if d.get("night") and x["codec"] in NO_NIGHT:
            return self.err(409, "unsupported")
        s = x["state"]
        if "on" in d:
            s["on"] = d["on"]
        if "brightness" in d:
            s.update(brightness=d["brightness"], night=False)
        if "ct_k" in d:
            s.update(ct_k=min(max(d["ct_k"], x["ct_min_k"]), x["ct_max_k"]), night=False)
        if d.get("night"):
            s.update(on=True, night=True)
        s.update(source="bridge", set_at=now())
        b.ble["sent"] += len(d)
        b.log("I", "lamp", "%s: %s" % (x["topic"], " ".join("%s=%s" % (k, json.dumps(v)) for k, v in d.items())))
        self.send(202, b.view(x))

    def post_lamp_send(self, uid, what, query):
        b = self.b
        x = b.lamp(uid)
        if not x:
            return self.err(404, "not_found")
        b.ble["sent"] += 1
        if what == "blink":
            x["state"].update(on=True, source="bridge", set_at=now())
        b.log("I", "lamp", "%s: %s (%s, ID 0x%X)" % (x["topic"], what, x["codec"], x["id"]))
        self.send(202, {})

    # ---- pairing ---------------------------------------------------------------------

    def post_pairing(self, query):
        b, d = self.b, self.json_body() or {}
        fam = d.get("family")
        codecs = CODECS if fam == "all" else next((f["codecs"] for f in FAMILIES if f["id"] == fam), None)
        if codecs is None:
            return self.err(400, "bad_family")
        if b.pairing and b.pairing_view()["phase"] == "sending":
            return self.err(409, "busy")
        b.pairing = {"family": fam, "id": random.randint(0x100000, 0xFFFFFF), "index": 1, "codecs": list(codecs),
                     "seconds": PAIR_SECONDS, "started": now()}
        b.ble["sent"] += len(codecs)
        b.log("I", "ble", "pairing %s as ID 0x%X: Pair in %d codecs for %d s" % (fam, b.pairing["id"], len(codecs), PAIR_SECONDS))
        p = b.pairing
        self.send(202, {"id": p["id"], "index": p["index"], "codecs": p["codecs"], "seconds": p["seconds"]})

    def get_pairing(self, query):
        self.send(200, self.b.pairing_view())

    def delete_pairing(self, query):
        b = self.b
        if b.pairing:
            b.log("I", "ble", "pairing abandoned")
        b.pairing = None
        self.send(200, {})

    def post_pairing_test(self, query):
        b, d = self.b, self.json_body() or {}
        if not b.pairing:
            return self.err(409, "no_pairing")
        if d.get("codec") not in b.pairing["codecs"]:
            return self.err(400, "bad_codec")
        b.ble["sent"] += 2
        b.log("I", "ble", "pairing test: blink with %s, ID 0x%X" % (d["codec"], b.pairing["id"]))
        self.send(202, {})

    def post_pairing_finish(self, query):
        b, d = self.b, self.json_body() or {}
        p = b.pairing
        if not p:
            return self.err(409, "no_pairing")
        if d.get("codec") not in p["codecs"]:
            return self.err(400, "bad_codec")
        if not self.check_name(d.get("name")):
            return self.err(400, "bad_request")
        if len(b.lamps) >= MAX_LAMPS:
            return self.err(409, "lamp_limit")
        x = b.add_lamp(d["name"].strip(), d["codec"], p["id"], p["index"])
        b.pairing = None
        b.log("I", "lamp", "paired %s (%s, ID 0x%X)" % (x["topic"], x["codec"], x["id"]))
        self.send(201, b.view(x))

    # ---- listening -------------------------------------------------------------------

    def post_listen(self, query):
        b, d = self.b, self.json_body() or {}
        secs = d.get("seconds")
        if not (is_int(secs) and 10 <= secs <= 300):
            return self.err(400, "bad_request")
        b.listen = {"running": True, "seconds": secs, "started": now(), "heard": {}, "raw": {}, "next": 0}
        b.log("I", "ble", "listening for %d s" % secs)
        self.send(202, {})

    def get_listen(self, query):
        self.send(200, self.b.listen_view())

    def delete_listen(self, query):
        b = self.b
        if b.listen and b.listen["running"]:
            b.listen["running"] = False
            b.log("I", "ble", "listening stopped")
        self.send(200, {})

    # ---- bridge ------------------------------------------------------------------------

    def get_bridge(self, query):
        self.send(200, self.b.bridge_view())

    def put_network(self, query):
        b, d = self.b, self.json_body()
        if d is None or "hostname" not in d:
            return self.err(400, "bad_request")
        h = d["hostname"]
        if h is not None and (not isinstance(h, str) or not HOST_RE.match(h)):
            return self.err(400, "bad_hostname")
        b.hostname = h or HOSTNAME
        b.wifi["hostname"] = b.hostname
        b.log("I", "wifi", "host name %s.local" % b.hostname)
        self.send(200, {"hostname": b.hostname})

    def get_logs(self, query):
        try:
            since = int((query.get("since") or ["0"])[-1])
        except ValueError:
            return self.err(400, "bad_request")
        self.send(200, {"lines": [x for x in self.b.logs if x["seq"] > since]})

    def post_restart(self, query):
        self.b.log("I", "boot", "restart requested from the settings page")
        self.b.restart("restart")
        self.send(202, {})

    def post_factory_reset(self, query):
        b, d = self.b, self.json_body() or {}
        if str(d.get("bridge_id") or "").upper() != BRIDGE_ID:
            return self.err(400, "bad_confirm")
        if b.admin == "set" and not self.check_password(d):
            return
        b.log("W", "boot", "erasing every setting, restarting")

        code = b.hk["code"]

        def erased():
            # As right after installing: setup mode, nothing saved. HomeKit
            # pairings go too; its setup code stays (factory data).
            b.sc.update(mode="setup", admin="unset")
            b.reset()
            b.hk["code"] = code
            b.seq, b.logs = 0, []  # the restart logs its own boot line
        b.restart("power_on", erased)
        self.send(202, {})

    # ---- MQTT --------------------------------------------------------------------------

    def mqtt_view(self):
        m = self.b.mqtt
        return {"enabled": m["enabled"], "host": m["host"], "port": m["port"], "user": m["user"],
                "password": {"set": m["password_set"]}, "topic": self.b.topic(), "topic_default": TOPIC_DEFAULT,
                "telemetry_s": m["telemetry_s"], "ha_discovery": m["ha_discovery"],
                "state": m["state"] if m["enabled"] else "off", "error": m["error"] if m["enabled"] else None}

    def get_mqtt(self, query):
        self.send(200, self.mqtt_view())

    def put_mqtt(self, query):
        b, d = self.b, self.json_body()
        if d is None:
            return self.err(400, "bad_request")
        m = b.mqtt
        host = d.get("host", m["host"])
        if not isinstance(host, str) or len(host.encode()) >= 64 or "/" in host:
            return self.err(400, "bad_host")
        port = d.get("port", m["port"])
        if not is_int(port) or not 1 <= port <= 65535:
            return self.err(400, "bad_port")
        for k in ("user", "password"):
            if d.get(k) is not None and (not isinstance(d[k], str) or len(d[k].encode()) >= 64):
                return self.err(400, "bad_request")
        # Null, empty or the default: follow the default.
        topic = d.get("topic", m["topic"])
        if topic in ("", TOPIC_DEFAULT):
            topic = None
        if topic is not None and (not isinstance(topic, str) or not TOPIC_RE.match(topic)):
            return self.err(400, "bad_topic")
        tele = d.get("telemetry_s", m["telemetry_s"])
        if not is_int(tele) or not 10 <= tele <= 3600:
            return self.err(400, "bad_request")
        if d.get("enabled", m["enabled"]) and not host:
            return self.err(400, "bad_host")
        for k in ("enabled", "host", "port", "user", "telemetry_s", "ha_discovery"):
            if k in d:
                m[k] = d[k]
        if "topic" in d:
            m["topic"] = topic
        if "password" in d:
            m["password_set"] = d["password"] is not None
        if not m["enabled"]:
            m.update(state="off", error=None)
            b.log("I", "mqtt", "off")
            return self.send(202, {})
        m.update(state="connecting", error=None)

        def done():
            with b.lock:
                if b.sc["mqtt"] == "error" or m["host"] == "fail":
                    m.update(state="error", error="refused")
                    b.log("E", "mqtt", "connect to %s:%s failed: connection refused" % (m["host"], m["port"]))
                else:
                    m.update(state="connected", error=None)
                    b.log("I", "mqtt", "connected to %s:%s" % (m["host"], m["port"]))
        later(1.6, done)
        self.send(202, {})

    # ---- HomeKit ------------------------------------------------------------------------

    def get_homekit(self, query):
        hk = self.b.hk
        # Asking while unpaired reopens pairing; here a Home app then pairs.
        if hk["running"] and not hk["paired"] and not hk["pair_at"]:
            hk["pair_at"] = now() + 20
        self.send(200, self.b.hk_view())

    def put_homekit(self, query):
        b, d = self.b, self.json_body()
        if d is None or not isinstance(d.get("enabled"), bool):
            return self.err(400, "bad_request")
        hk = b.hk
        if d["enabled"]:
            hk["enabled"] = True
            b.hk_start()
            return self.send(200, b.hk_view())
        hk.update(enabled=False, error=None)
        if not hk["running"]:
            return self.send(200, b.hk_view())
        b.log("I", "hap", "HomeKit turned off, restarting")
        b.restart("restart", down_s=3)
        self.send(202, {"restart": True})

    def delete_homekit_pairings(self, query):
        b = self.b
        hk = b.hk
        if not hk["running"]:
            return self.err(409, "not_running")
        removed = hk["controllers"]

        def fresh():
            hk.update(paired=False, controllers=0, code=new_hk_code(), pair_at=None)
        b.log("W", "hap", "removed %d pairings, restarting with a new identity" % removed)
        b.restart("restart", fresh, down_s=3)
        self.send(200, {"removed": removed, "restart": True})

    # ---- firmware ------------------------------------------------------------------------

    def get_firmware(self, query):
        b = self.b
        self.send(200, {"version": b.version, "slot": b.slot, "previous": None, "source": OTA_SOURCE,
                        "chip": "ESP32", "build": "esp32-4mb", "ota": dict(b.ota)})

    def _ota_busy(self):
        return self.b.ota["phase"] in ("download", "upload", "verify", "restart")

    def _release_notes(self):
        return [l[2:].strip() for l in RELEASE_NOTES.splitlines() if l.startswith("- ")]

    def post_firmware_check(self, query):
        b, outcome = self.b, self.b.sc["release"]
        if self._ota_busy():
            return self.err(409, "busy")
        if outcome == "offline":
            return self.err(409, "offline")
        if outcome == "failed":
            b.log("W", "ota", "Release check failed: ESP_ERR_HTTP_CONNECT, HTTP 0")
            return self.err(502, "check_failed")
        if outcome == "newer" and b.version != RELEASE:
            b.log("I", "ota", "Latest release %s, newer than this version" % RELEASE)
            return self.send(200, {"latest": RELEASE, "available": True, "notes": self._release_notes()})
        b.log("I", "ota", "Latest release %s" % b.version)
        self.send(200, {"latest": b.version, "available": False, "notes": []})

    def post_firmware_install(self, query):
        b, outcome = self.b, self.b.sc["install"]
        if self._ota_busy():
            return self.err(409, "busy")
        if b.sc["release"] == "offline":
            return self.err(409, "offline")
        if b.sc["release"] != "newer" or b.version == RELEASE:
            return self.err(502, "check_failed")
        sized = outcome != "nosize"
        b.ota.update(phase="download", pct=0 if sized else None, error=None, version=RELEASE)
        b.log("I", "ota", "Downloading version %s" % RELEASE)

        def run():
            for pct in range(0, 101, 5):
                time.sleep(0.3)
                with b.lock:
                    if outcome == "download_failed" and pct >= 40:
                        b.ota.update(phase="rejected", pct=None, error="download_failed")
                        b.log("W", "ota", "Install failed: download_failed (ESP_ERR_HTTP_FETCH_HEADER)")
                        return
                    if outcome == "not_newer":
                        b.ota.update(phase="rejected", pct=None, error="not_newer")
                        b.log("W", "ota", "Downloaded image %s is not newer than %s" % (b.version, b.version))
                        return
                    if sized:
                        b.ota["pct"] = pct
            with b.lock:
                b.ota.update(phase="verify", pct=None)
            time.sleep(1.0)
            with b.lock:
                if outcome == "bad_signature":
                    b.ota.update(phase="rejected", pct=None, error="bad_signature")
                    b.log("W", "ota", "Install failed: bad_signature (ESP_ERR_OTA_VALIDATE_FAILED)")
                    return
                b.log("I", "ota", "Version %s downloaded and its signature checked; restarting" % RELEASE)
                b.ota.update(phase="restart", pct=None)

            def swap():
                if outcome == "rollback":
                    b.ota.update(phase="idle", pct=None, error=None, version=None)
                    b.reset_reason = "rollback"
                    b.log("E", "ota", "new firmware didn't start, rolled back")
                else:
                    b.version = RELEASE
                    b.slot = "ota_1" if b.slot == "ota_0" else "ota_0"
                    b.ota.update(phase="done", pct=None, error=None, version=RELEASE)
            b.restart("update", swap)
        threading.Thread(target=run, daemon=True).start()
        self.send(202, {})

    def post_firmware_upload(self, query):
        b, data = self.b, self._body
        outcome = b.sc["upload"]
        if outcome == "auto":
            if not data or data[0] != 0xE9:
                outcome = "not_firmware"
            elif b"CHIP-S3" in data:
                outcome = "wrong_chip"
            elif b"BROKEN" in data:
                outcome = "upload_failed"
            elif b"UNSIGNED" in data:
                outcome = "unsigned"
            elif b"ROLLBACK" in data:
                outcome = "rollback"
            else:
                outcome = "ok"
        if outcome == "busy":
            return self.err(409, "busy")
        b.ota.update(phase="verify", pct=None, error=None)
        if outcome in ("not_firmware", "wrong_chip", "wrong_build", "unsigned", "bad_signature", "upload_failed"):
            b.ota.update(phase="rejected", pct=None, error=outcome)
            b.log("W", "ota", "rejected upload (%d bytes): %s, boot slot unchanged" % (len(data), outcome))
            extra = {"wrong_chip": {"image_chip": "ESP32-S3", "chip": "ESP32"},
                     "wrong_build": {"image_flash": "8MB", "flash": "4MB"}}.get(outcome, {})
            return self.send(400, dict({"error": outcome}, **extra))
        b.log("I", "ota", "received %d bytes, restarting into the new firmware" % len(data))

        def swap():
            if outcome == "rollback":
                # The old image starts afresh: idle, with "rollback" as
                # the restart reason.
                b.ota.update(phase="idle", pct=None, error=None)
                b.reset_reason = "rollback"
                b.log("E", "ota", "new firmware didn't start, rolled back")
            else:
                b.version = UPLOADED
                b.slot = "ota_1" if b.slot == "ota_0" else "ota_0"
                b.ota.update(phase="done", pct=None, error=None)
        b.restart("update", swap)
        self.send(200, {})


class Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, bridge, verbose):
        super().__init__(addr, Handler)
        self.bridge = bridge
        self.verbose = verbose
        self.built_at = 0
        self.build_lock = threading.Lock()

    def sources_mtime(self):
        files = (list((ROOT / "web" / "src").glob("*")) + list(I18N_SRC.rglob("*.json"))
                 + [ROOT / "tools" / "i18n.py", ROOT / "tools" / "build_web.py"])
        return max((f.stat().st_mtime for f in files), default=0)

    def rebuild_if_changed(self):
        with self.build_lock:
            m = self.sources_mtime()
            if m <= self.built_at and (DIST / "index.html.gz").exists():
                return
            build()
            self.built_at = m


def build():
    r = subprocess.run([sys.executable, "-B", str(ROOT / "tools" / "build_web.py"), "--i18n", str(I18N_SRC),
                        "--out", str(DIST), "--warn-size"])
    if r.returncode:
        print("mock: build_web.py failed; serving the last good build", file=sys.stderr)


def fmt_scenario(sc):
    return ",".join("%s=%s" % (k, v) for k, v in sc.items() if v != DEFAULTS[k]) or "(defaults)"


def parse_scenario(text):
    sc = dict(DEFAULTS)
    for item in filter(None, (text or "").split(",")):
        k, _, v = item.partition("=")
        k, v = k.strip(), v.strip()
        if k not in SCENARIOS or v not in SCENARIOS[k][0]:
            raise SystemExit("unknown scenario %r; choices:\n%s" % (item, scenario_help()))
        sc[k] = v
    return sc


def scenario_help():
    return "\n".join("  %-9s %-58s %s" % (k, "|".join(v[0]), v[1]) for k, v in SCENARIOS.items())


def main():
    ap = argparse.ArgumentParser(description="A fake LampSmartBridge32 for web UI work.",
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="scenarios (first value is the default):\n" + scenario_help())
    ap.add_argument("--port", type=int, default=8090)
    ap.add_argument("--bind", default="127.0.0.1", help="address to listen on (default 127.0.0.1)")
    ap.add_argument("--scenario", default="", help="comma-separated key=value pairs, see below")
    ap.add_argument("-v", "--verbose", action="store_true", help="log every request")
    ap.add_argument("--i18n", default=str(i18n.I18N_DIR),
                    help="language data to build the page from (default: i18n); for example a copy "
                         "made by 'tools/i18n.py pseudo', to spot text that bypasses the string tables")
    args = ap.parse_args()
    global I18N_SRC
    I18N_SRC = Path(args.i18n).resolve()

    sc = parse_scenario(args.scenario)
    bridge = Bridge(sc, args.port)
    server = Server((args.bind, args.port), bridge, args.verbose)
    server.rebuild_if_changed()
    threading.Thread(target=bridge.ticker, daemon=True).start()
    sys.stdout.reconfigure(line_buffering=True)
    print("mock: serving on http://localhost:%d (as the setup hotspot) and http://127.0.0.1:%d (as the home network)"
          % (args.port, args.port))
    print("mock: scenario %s; admin password when set: %s" % (fmt_scenario(sc), ADMIN_PASSWORD))
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
