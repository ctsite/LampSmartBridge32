#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Take the website's screenshots of the bridge's page with headless Chrome.

Starts tools/mock_server.py on a free local port, gives it three made-up
LampSmart Pro lamps with random IDs (nothing from a real bridge), and saves
the lamp page, the lamp list and the Add Lamp page in each site language as
site/assets/shot-<screen>-<language>.webp (PNG when cwebp is missing). Run
it after changing the web UI, then tools/build_site.py, since the pages name
each image by a hash of its content.

Chrome is driven over the DevTools protocol, so the page is laid out at a
phone's width and its screen animation is off when the picture is taken.

    python3 tools/site_shots.py [--chrome PATH] [--out DIR]
"""

import argparse
import base64
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
from http.cookiejar import CookieJar
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHROMES = [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Applications/Chromium.app/Contents/MacOS/Chromium",
    "google-chrome", "google-chrome-stable", "chromium", "chromium-browser",
]

TEXT = ROOT / "i18n" / "site.json"
# What each lamp is doing: (lamp number, command).
STATES = [(0, {"scene": "reading"}), (1, {"on": False}), (2, {"scene": "cozy"})]
SCREENS = [("lamp", "#lamp/{uid0}"), ("lamps", "#lamps"), ("add", "#add")]
WIDTH, HEIGHT, SCALE = 390, 844, 2
# The mock's admin password (tools/mock_server.py, admin=set).
MOCK_PASSWORD = "lampsmart"
NO_MOTION = "*,*::before,*::after{animation:none!important;transition:none!important}"


def find_chrome(given):
    for c in [given] if given else CHROMES:
        path = c if os.path.isabs(c) else shutil.which(c)
        if path and os.path.exists(path):
            return path
    sys.exit("site_shots: Chrome not found; give its path with --chrome")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


OPENER = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(CookieJar()))


def api(base, method, path, body=None):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(base + path, data=data, method=method,
                                 headers={"Content-Type": "application/json", "X-LampSmart": "1"})
    with OPENER.open(req, timeout=5) as r:
        raw = r.read()
        return json.loads(raw) if raw else None


def wait_ready(base, proc):
    for _ in range(100):
        if proc.poll() is not None:
            sys.exit("site_shots: the mock server stopped")
        try:
            return api(base, "GET", "/api/info")
        except OSError:
            time.sleep(0.1)
    sys.exit("site_shots: the mock server didn't start")


class DevTools:
    """Just enough of a WebSocket client (RFC 6455) for one DevTools target."""

    def __init__(self, ws_url):
        u = urllib.parse.urlsplit(ws_url)
        self.sock = socket.create_connection((u.hostname, u.port), timeout=30)
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall(("GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                           "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n"
                           % (u.path, u.hostname, u.port, key)).encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(1)
            if not chunk:
                raise OSError("DevTools closed the connection")
            head += chunk
        if b" 101 " not in head.split(b"\r\n", 1)[0]:
            raise OSError("DevTools refused the WebSocket")
        self.next_id = 0

    def _read(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise OSError("DevTools closed the connection")
            buf += chunk
        return buf

    def _frame(self):
        data = b""
        while True:
            b0, b1 = self._read(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._read(8))[0]
            data += self._read(n)
            if b0 & 0x80:
                return data

    def call(self, method, **params):
        self.next_id += 1
        msg = json.dumps({"id": self.next_id, "method": method, "params": params}).encode()
        n = len(msg)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else
                                bytes([0x80 | 126]) + struct.pack(">H", n) if n < 65536 else
                                bytes([0x80 | 127]) + struct.pack(">Q", n))
        mask = os.urandom(4)
        self.sock.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(msg)))
        while True:
            reply = json.loads(self._frame())
            if reply.get("id") == self.next_id:
                if "error" in reply:
                    raise OSError("%s: %s" % (method, reply["error"]))
                return reply.get("result", {})

    def evaluate(self, expr):
        return self.call("Runtime.evaluate", expression=expr, returnByValue=True, awaitPromise=True).get("result", {}).get("value")


def open_chrome(chrome, profile):
    proc = subprocess.Popen([chrome, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
                             "--no-default-browser-check", "--remote-debugging-port=0",
                             "--user-data-dir=" + profile, "about:blank"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    port_file = Path(profile) / "DevToolsActivePort"
    for _ in range(100):
        if port_file.exists() and port_file.read_text().strip():
            break
        time.sleep(0.1)
    else:
        proc.kill()
        sys.exit("site_shots: Chrome didn't open its DevTools port")
    port = int(port_file.read_text().split()[0])
    with urllib.request.urlopen("http://127.0.0.1:%d/json/list" % port, timeout=5) as r:
        page = next(t for t in json.load(r) if t.get("type") == "page")
    dt = DevTools(page["webSocketDebuggerUrl"])
    dt.call("Emulation.setDeviceMetricsOverride", width=WIDTH, height=HEIGHT, deviceScaleFactor=SCALE, mobile=True)
    return proc, dt


def shoot(dt, url, png):
    dt.call("Page.navigate", url=url)
    # Loaded when the screen is in and no skeleton rows wait for data.
    for _ in range(100):
        time.sleep(0.1)
        if dt.evaluate("document.readyState==='complete'&&!!document.querySelector('.scr')"
                       "&&!document.querySelector('.sk')"):
            break
    else:
        sys.exit("site_shots: %s didn't load" % url)
    dt.evaluate("var s=document.createElement('style');s.textContent=%s;document.head.appendChild(s);1"
                % json.dumps(NO_MOTION))
    time.sleep(0.6)
    data = dt.call("Page.captureScreenshot", format="png")["data"]
    png.write_bytes(base64.b64decode(data))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--chrome", help="Chrome or Chromium to run headless")
    ap.add_argument("--out", default=str(ROOT / "site" / "assets"), help="where the images go")
    a = ap.parse_args(argv)
    chrome = find_chrome(a.chrome)
    cwebp = shutil.which("cwebp")
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)

    port = free_port()
    base = "http://127.0.0.1:%d" % port
    mock = subprocess.Popen([sys.executable, str(ROOT / "tools" / "mock_server.py"), "--port", str(port),
                             "--scenario", "mode=normal,admin=set,lamps=none,via=home,mqtt=ok,homekit=ok"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    browser = None
    try:
        wait_ready(base, mock)
        api(base, "POST", "/api/login", {"password": MOCK_PASSWORD})
        with tempfile.TemporaryDirectory() as tmp:
            browser, dt = open_chrome(chrome, str(Path(tmp) / "profile"))
            # Signed in, so the lamp list shows no password warning.
            dt.call("Page.navigate", url=base + "/api/info")
            time.sleep(0.5)
            status = dt.evaluate("fetch('/api/login',{method:'POST',headers:{'Content-Type':'application/json',"
                                 "'X-LampSmart':'1'},body:JSON.stringify({password:%s})}).then(function(r){return r.status})"
                                 % json.dumps(MOCK_PASSWORD))
            if status != 200:
                sys.exit("site_shots: signing in to the mock failed (%s)" % status)
            shot = 0
            text = json.loads(TEXT.read_text(encoding="utf-8"))
            for site_code, info in text["languages"].items():
                ui_code, names = info["ui"], text[site_code]["shot_lamp_names"]
                for lamp in api(base, "GET", "/api/lamps")["lamps"]:
                    api(base, "DELETE", "/api/lamps/" + lamp["uid"])
                api(base, "PUT", "/api/lang", {"lang": ui_code})
                uids = [api(base, "POST", "/api/lamps", {"name": n, "codec": "lampsmart_v3"})["uid"] for n in names]
                for i, cmd in STATES:
                    api(base, "POST", "/api/lamps/%s/command" % uids[i], cmd)
                for screen, frag in SCREENS:
                    shot += 1
                    png = Path(tmp) / ("%s-%s.png" % (screen, site_code))
                    # A new query each time, so every screenshot is a fresh load.
                    shoot(dt, "%s/?shot=%d%s" % (base, shot, frag.format(uid0=uids[0])), png)
                    if cwebp:
                        dest = out / ("shot-%s-%s.webp" % (screen, site_code))
                        subprocess.run([cwebp, "-quiet", "-q", "86", str(png), "-o", str(dest)], check=True)
                    else:
                        dest = out / ("shot-%s-%s.png" % (screen, site_code))
                        shutil.copyfile(png, dest)
                    print("site_shots: %s (%d bytes)" % (dest.relative_to(ROOT), dest.stat().st_size))
            dt.call("Browser.close")
    finally:
        if browser:
            try:
                browser.wait(timeout=10)
            except subprocess.TimeoutExpired:
                browser.kill()
        mock.terminate()
        mock.wait(timeout=10)


if __name__ == "__main__":
    main()
