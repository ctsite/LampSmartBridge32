#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decode lamp commands in a capture from the BLE capture firmware (tools/scanner).

    python3 tools/decode_capture.py capture.log            # lamp frames, in order
    python3 tools/decode_capture.py --near -60 capture.log # also undecoded adverts this loud
    python3 tools/decode_capture.py --selftest

Decoders, each checked by --selftest against published frames:

- LampSmart Pro V2/V3 (F0 08), written from the protocol description in
  katriyda/lampsmart-pro-remote, docs/ble-protocol.md (MIT, Copyright (c)
  2026 katriyda), with the whitening offset ha-ble-adv adds for variant
  bytes other than 80.
- LampSmart Pro V1 (77 F8) and the iPhone app's V1 (F9 08), ported from
  NicoIIT/ha-ble-adv, codecs/fanlamp.py.
- Zhi Jia and Zhi Guang v0/v1/v2, Zhi Guang 2 (Zhi Mei v2) and the Zhi Jia
  remote, ported from NicoIIT/ha-ble-adv, custom_components/ble_adv/codecs
  (MIT, Copyright (c) 2019 - 2025 @NicoIIT).

Both MIT notices are in THIRD_PARTY_NOTICES.md. Every decoder is tried on
every AD structure, whatever its type: an app on an iPhone can't send
manufacturer data, so a known encoding may arrive under another AD type.

Standard library only.
"""

import argparse
import re
import sys
from binascii import crc_hqx

# ---------------------------------------------------------------- primitives


def whiten(buf, seed):
    """7-bit LFSR whitening (x^7 + x^4 + 1); applying it twice restores buf."""
    out = bytearray()
    r = seed
    for val in buf:
        mask = 0
        for j in range(8):
            r <<= 1
            if r & 0x80:
                r ^= 0x11
                mask |= 1 << j
            r &= 0x7F
        out.append(val ^ mask)
    return out


def rev8(x):
    x = ((x & 0x55) << 1) | ((x & 0xAA) >> 1)
    x = ((x & 0x33) << 2) | ((x & 0xCC) >> 2)
    return ((x & 0x0F) << 4) | ((x & 0xF0) >> 4)


def rev16(x):
    return (rev8(x & 0xFF) << 8) | rev8(x >> 8)


def crc16_ccitt(data, init):
    """CRC-16/CCITT, poly 0x1021, MSB first, no final XOR."""
    crc = init
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def crc16_x25(data):
    """CRC-16 poly 0x8408 (reflected), init and final XOR 0xFFFF."""
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc ^ 0xFFFF


def crc16_rev_ccitt(data):
    """CCITT over bit-reversed bytes, init 0xFFFF, result reversed and inverted."""
    crc = crc_hqx(bytes(rev8(b) for b in data), 0xFFFF)
    return rev16(crc ^ 0xFFFF)


def _rotl8(x, s):
    return ((x << s) | (x >> (8 - s))) & 0xFF


def _make_sbox():
    sbox = [0] * 256
    p = q = 1
    while True:
        p = (p ^ (p << 1) ^ (0x1B if p & 0x80 else 0)) & 0xFF
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        sbox[p] = q ^ _rotl8(q, 1) ^ _rotl8(q, 2) ^ _rotl8(q, 3) ^ _rotl8(q, 4) ^ 0x63
        if p == 1:
            break
    sbox[0] = 0x63
    return sbox


SBOX = _make_sbox()


def _xtime(a):
    return ((a << 1) ^ 0x1B) & 0xFF if a & 0x80 else a << 1


def aes128_encrypt(key, block):
    """AES-128 encryption of one 16-byte block (FIPS-197)."""
    w = [list(key[i:i + 4]) for i in range(0, 16, 4)]
    rcon = 1
    for i in range(4, 44):
        t = list(w[i - 1])
        if i % 4 == 0:
            t = [SBOX[b] for b in t[1:] + t[:1]]
            t[0] ^= rcon
            rcon = _xtime(rcon)
        w.append([a ^ b for a, b in zip(w[i - 4], t)])
    s = [b ^ k for b, k in zip(block, sum(w[0:4], []))]
    for rnd in range(1, 11):
        s = [SBOX[b] for b in s]
        s = [s[r + 4 * ((c + r) % 4)] for c in range(4) for r in range(4)]
        if rnd < 10:
            m = []
            for c in range(4):
                a = s[4 * c:4 * c + 4]
                x = a[0] ^ a[1] ^ a[2] ^ a[3]
                m += [a[r] ^ x ^ _xtime(a[r] ^ a[(r + 1) % 4]) for r in range(4)]
            s = m
        s = [b ^ k for b, k in zip(s, sum(w[4 * rnd:4 * rnd + 4], []))]
    return bytes(s)


# ---------------------------------------------------------------- LampSmart Pro

XBOXES = bytes.fromhex(
    "b7fd9326363ff7cc34a5e5f171d8311504c723c31896059a071280e2eb27b275"
    "d0efaafb434d338545f9027f503c9fa851a3408f929d38f5bcb6da2110fff3d2"
    "e0323a0a4906245cc2d3ac629195e479e7c8376d8dd54ea96c56f4ea657aae08"
    "e1f8981169d98e949b1e87e9ce5528df8ca1890dbfe6426841992d0fb054bb16")
LSP_KEY_TAIL = XBOXES[96 + 19:]

LSP_NAMES = {
    0x28: "pair", 0x45: "unpair", 0x10: "on (b21=1: scene on)", 0x11: "off",
    0x12: "aux on", 0x13: "aux off", 0x21: "levels (b22 cold, b23 warm)", 0x23: "night",
    0x1C: "rgb on/off", 0x1E: "rgb cycle on", 0x1F: "rgb cycle off", 0x22: "rgb",
    0x1B: "rgb mode", 0x2E: "aux brightness", 0x41: "off timer (s)", 0x46: "scene save",
    0x47: "scene", 0x48: "scene reset", 0x6F: "generic", 0x33: "fan mode", 0x31: "fan speed",
    0x16: "fan sway", 0x15: "wind dir", 0xB0: "swing", 0x66: "warm", 0x67: "ventilation",
    0x69: "dry", 0x68: "bath", 0x52: "temperature", 0xE4: "aux speed", 0x2F: "aux pot",
}


def decode_lampsmart(ad_type, payload):
    if len(payload) != 26 or payload[:2] != b"\xf0\x08":
        return None
    f = bytearray(b"\x02\x01\x02\x1b\x16" + payload)
    seed = f[27] | f[28] << 8
    if crc16_ccitt(f[7:29], ~seed & 0xFFFF) != f[29] | f[30] << 8:
        return None
    salt = (f[8] & 3) << 5
    for i in range(9, 27):
        f[i] ^= XBOXES[((seed + i) & 0x1F) + salt] ^ (seed & 0xFF)
    tx = f[10]
    tag = f[24] | f[25] << 8
    tag_note = "none"
    if tag:
        calc = int.from_bytes(aes128_encrypt(bytes([seed & 0xFF, seed >> 8, tx]) + LSP_KEY_TAIL, bytes(f[8:24]))[:2], "little")
        tag_note = "ok" if (calc or 0xFFFF) == tag else "BAD"
    cmd = f[18] | f[19] << 8
    return {
        "codec": f"lampsmart b7={f[7]:02x}",
        "cmd": cmd, "name": LSP_NAMES.get(cmd, "?"),
        "args": f[20:24].hex(), "id": f"{int.from_bytes(f[13:17], 'little'):08x}",
        "index": f[17], "tx": tx,
        "more": f"type={f[11] | f[12] << 8:04x} b8={f[8]:02x} b26={f[26]:02x} tag={tag_note} seed={seed:04x}",
    }


def _reverse_bits(buf):
    return bytearray(int(f"{b:08b}"[::-1], 2) for b in buf)


LSP_V1_PREFIX = bytes([0xAA, 0x98, 0x43, 0xAF, 0x0B, 0x46, 0x46, 0x46])
LSP_V1_HEADER = b"\x77\xf8" + bytes(whiten(_reverse_bits(LSP_V1_PREFIX), 0x6F))
LSP_VI1_HEADER = b"\xf9\x08" + bytes(whiten(_reverse_bits(b"\x55" + LSP_V1_PREFIX), 0x6F))


def _lsp_v1_common(codec, d):
    """The 14 readable bytes of FanLampEncoderV1, the LampSmart Pro app's way."""
    seed = d[10] << 8 | d[11]
    if crc_hqx(bytes(d[:12]), seed ^ 0xFFFF) != d[12] << 8 | d[13] or d[9] != seed & 0xFF:
        return None
    if d[5] != (0x81 if d[0] == 0x28 else d[5] if d[0] == 0x22 else 0):
        return None
    gi = d[1] | d[2] << 8
    ident = (gi & 0xF0FF) | ((seed & 0xFF) ^ d[8]) << 16
    return {
        "codec": codec, "cmd": d[0], "name": LSP_NAMES.get(d[0], "?"),
        "args": bytes(d[3:6]).hex(), "id": f"{ident:06x}", "index": (gi >> 8) & 0x0F, "tx": d[6],
        "more": f"param={d[7]:02x} seed={seed:04x}",
    }


def decode_lampsmart_v1(ad_type, payload):
    if len(payload) != 26 or payload[:10] != LSP_V1_HEADER:
        return None
    d = _reverse_bits(whiten(payload[10:], 0x0C))
    if crc_hqx(bytes(d[:-2]), 0xA5BE) != d[-2] << 8 | d[-1]:
        return None
    return _lsp_v1_common("lampsmart_v1", d[:-2])


def decode_lampsmart_vi1(ad_type, payload):
    if len(payload) != 26 or payload[:11] != LSP_VI1_HEADER:
        return None
    d = _reverse_bits(whiten(payload[11:], 0x2B))
    if d[-1] != 0xAA:
        return None
    return _lsp_v1_common("lampsmart_vi1", d[:-1])


# ---------------------------------------------------------------- Zhi Jia family

ZJ_NAMES_V12 = {
    0xA2: "pair", 0xA3: "unpair", 0xD9: "timer (arg0 h)", 0xA5: "on", 0xA6: "off",
    0xAF: "light2 on", 0xB0: "light2 off", 0xDB: "fan fwd", 0xDA: "fan rev", 0xD7: "fan off",
    0xD6: "fan 1", 0xD5: "fan 2", 0xD4: "fan 3", 0xA7: "night", 0xA8: "cold/warm (arg0, arg1 of 250)",
    0xAD: "brightness (arg0 of 250)", 0xAE: "colour temp (arg0 of 250)", 0xC8: "rgb brightness",
    0xCA: "rgb", 0xBC: "rgb effect", 0xBE: "rgbk effect",
}
ZJ_NAMES_V0 = {
    0xB4: "pair", 0xB0: "unpair", 0xD4: "timer 1h", 0xD5: "timer 2h", 0xD6: "timer 4h", 0xD7: "timer 8h",
    0xB3: "on", 0xB2: "off", 0xB5: "brightness (arg2,arg1 of 1000)", 0xB7: "colour temp (arg2,arg1 of 1000)",
    0xA6: "light2 (arg0 1 on, 2 off)", 0xD9: "fan fwd", 0xDA: "fan rev", 0xD8: "fan off",
    0xD2: "fan 1", 0xD1: "fan 2", 0xD0: "fan 3", 0xA1: "night", 0xA2: "cold", 0xA3: "warm",
    0xA4: "cold+warm", 0xA7: "preset (arg0 1 cold, 2 warm, 3 both)",
}
ZM_NAMES_V2 = {
    0xB4: "pair", 0xB0: "unpair", 0xA5: "timer (arg0, arg1)", 0xB3: "on", 0xB2: "off",
    0xA6: "light2 (arg0 2 on, 1 off)", 0xB5: "brightness (arg2,arg1 of 1000)",
    0xB7: "colour temp, reversed (arg2,arg1 of 1000)", 0xA1: "night",
    0xA7: "preset (arg0 1 cold, 2 warm, 3 both)", 0xCA: "rgb",
}


def _pivot(buf, index, adjust):
    p = 0
    for i in index:
        p ^= buf[i]
    if adjust:
        p ^= ((p & 1) - 1) & 0xFF
    return bytearray(x ^ p for x in buf)


def _result(codec, names, cmd, args, ident, index, tx, more=""):
    return {"codec": codec, "cmd": cmd, "name": names.get(cmd, "?"),
            "args": bytes(args).hex(), "id": f"{ident:06x}", "index": index, "tx": tx, "more": more}


def _zj_v0(codec, header, prefix):
    def dec(ad_type, raw):
        if len(raw) != 3 + 13 or raw[:3] != header:
            return None
        buf = whiten(whiten(raw[3:], 0x37), 0x7F)
        if crc16_x25(buf[:-2]) != int.from_bytes(buf[-2:], "little") or buf[:3] != prefix:
            return None
        d = _pivot(buf[3:-2], (0, 1, 6, 7), False)
        return _result(codec, ZJ_NAMES_V0, d[4], (d[1], d[3], d[1] ^ d[7]),
                       d[0] | d[5] << 8, d[2], d[0] ^ d[6])
    return dec


def _zj_common(codec, names, d, mac):
    if bytes([d[7], d[10], d[13] ^ d[4]]) != mac:
        return None
    ident = d[2] | (d[12] ^ d[2]) << 8 | (d[15] ^ d[9]) << 16
    return _result(codec, names, d[9], (d[0], d[3], d[5]), ident, d[6], d[4])


def _zj_v1(codec, header, prefix, mac):
    def dec(ad_type, raw):
        if len(raw) != 3 + 23 or raw[:3] != header:
            return None
        buf = whiten(raw[3:], 0x37)
        if crc16_x25(buf[:-2]) != int.from_bytes(buf[-2:], "little") or buf[:4] != prefix:
            return None
        d = _pivot(buf[4:-2], (2, 4, 9, 12, 13, 15), True)
        if d[8] or d[11] or d[7] != d[14]:
            return None
        return _zj_common(codec, ZJ_NAMES_V12, d, mac)
    return dec


def _zj_v2(codec, mac):
    def dec(ad_type, raw):
        if len(raw) != 2 + 24 or raw[:2] != b"\x22\x9d":
            return None
        b1 = whiten(raw[2:], 0x6F)
        b2 = whiten(b1[:-2], 0xD3) + b1[-2:]
        if any(b2[-7:]):
            return None
        d = _pivot(b2[:-7], (3, 7, 11, 12, 13, 15), True)
        if d[2] ^ d[3] ^ d[4] ^ d[7] != d[8] or d[11] or d[2] ^ d[3] ^ d[4] ^ d[9] != d[14]:
            return None
        return _zj_common(codec, ZJ_NAMES_V12, d, mac)
    return dec


def _zj_remote(codec, mac):
    def dec(ad_type, raw):
        if len(raw) != 2 + 17 or raw[:2] != b"\xf0\xff":
            return None
        d = bytearray(x ^ raw[2 + 5] for x in raw[2:])
        if d[8] != 0x01 or d[11] != 0x02 or d[2] != d[14]:
            return None
        return _zj_common(codec, ZJ_NAMES_V12, d, mac)
    return dec


def _zm_v2(codec, header, prefix):
    footer = bytes(range(0x10, 0x1A))
    def dec(ad_type, raw):
        if len(raw) != 3 + 13 + 10 or raw[:3] != header or raw[16:] != footer:
            return None
        buf = whiten(raw[3:16], 0x48)
        if crc16_rev_ccitt(buf[:-2]) != int.from_bytes(buf[-2:], "little") or buf[:3] != prefix:
            return None
        d = bytearray(buf[3:-2])
        p = d[0] ^ d[1] ^ d[6] ^ d[7]
        d = bytearray(x ^ p for x in d)
        return _result(codec, ZM_NAMES_V2, d[4], (d[1], d[3], d[7] ^ d[1]),
                       d[5] | d[0] << 8, d[2], d[6] ^ d[0])
    return dec


H_F9 = b"\xf9\x08\x49"
MAC_ZJ = b"\x19\x01\x10"
MAC_ZG = b"\x20\x03\x05"

DECODERS = [
    ("lampsmart", decode_lampsmart),
    ("lampsmart_v1", decode_lampsmart_v1),
    ("lampsmart_vi1", decode_lampsmart_vi1),
    ("zhijia_v0", _zj_v0("zhijia_v0", H_F9, b"\x08\x80\x98")),
    ("zhiguang_v0", _zj_v0("zhiguang_v0", H_F9, b"\x33\xaa\x55")),
    ("zhijia_v1", _zj_v1("zhijia_v1", H_F9, b"\x55\x08\x80\x98", MAC_ZJ)),
    ("zhiguang_v1", _zj_v1("zhiguang_v1", H_F9, b"\xa0\xc0\x04\x04", MAC_ZG)),
    ("zhijia_v2", _zj_v2("zhijia_v2", MAC_ZJ)),
    ("zhiguang_v2", _zj_v2("zhiguang_v2", MAC_ZG)),
    ("zhiguang2_v2", _zm_v2("zhiguang2_v2", H_F9, b"\x33\xaa\x55")),
    ("zhijia_vr1", _zj_remote("zhijia_vr1", MAC_ZG)),
]


def ad_structures(data):
    """Split advertising data into (type, payload) pairs."""
    out, i = [], 0
    while i < len(data):
        n = data[i]
        if n == 0 or i + 1 + n > len(data):
            break
        out.append((data[i + 1], bytes(data[i + 2:i + 1 + n])))
        i += 1 + n
    return out


def decode_advert(data):
    """Every decoder that accepts one of the advert's AD structures."""
    hits = []
    for ad_type, payload in ad_structures(data):
        for _, dec in DECODERS:
            r = dec(ad_type, payload)
            if r:
                r["ad_type"] = ad_type
                hits.append(r)
    return hits


# ---------------------------------------------------------------- capture files

LINE = re.compile(r"^(\S+) (ADV[+-]|HB|BOOT) ?(.*)$")


def read_capture(path):
    """ADV+ lines joined with their ADV- line. Ids restart when the board
    restarts, so they are counted per boot: a BOOT line, or a clock that
    went backwards, starts a new one."""
    adverts, ends = [], {}
    boot, last_t = 0, -1
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.match(line.strip())
            if not m:
                continue
            kv = dict(tok.split("=", 1) for tok in m.group(3).split() if "=" in tok)
            t = int(kv.get("t", kv.get("last", -1)))
            if m.group(2) == "BOOT" or 0 <= t < last_t - 5000:
                boot += 1
                last_t = -1
            last_t = max(last_t, t)
            if m.group(2) == "ADV+":
                kv["clock"] = m.group(1)
                kv["key"] = (boot, kv["id"])
                adverts.append(kv)
            elif m.group(2) == "ADV-":
                ends[(boot, kv["id"])] = kv
    for a in adverts:
        e = ends.get(a["key"])
        a["n"] = e["n"] if e else "?"
        a["span"] = f"{int(e['last']) - int(e['first'])}" if e else "?"
        a["rssi_max"] = e["rssi"] if e else a["rssi"]
    return adverts


def report(path, near):
    found = 0
    for a in read_capture(path):
        data = bytes.fromhex(a["data"])
        hits = decode_advert(data)
        head = f"{a['clock']} #{a['id']:<5} n={a['n']:<4} span={a['span']:>5}ms rssi={a['rssi_max']:>4} evt={a['evt']} {a['addr']}"
        if hits:
            found += 1
            for r in hits:
                print(f"{head}\n    {r['codec']}: cmd={r['cmd']:02x} {r['name']}  args={r['args']}"
                      f"  id={r['id']} index={r['index']} tx={r['tx']} ad=0x{r['ad_type']:02x} {r['more']}".rstrip())
        elif near is not None and int(a["rssi_max"]) >= near:
            ads = " ".join(f"[{t:02x}]{p.hex()}" for t, p in ad_structures(data))
            print(f"{head}\n    undecoded: {ads}")
    print(f"-- {found} lamp frame(s) decoded", file=sys.stderr)


# ---------------------------------------------------------------- self-test

SELFTEST = [
    # LampSmart Pro V3 gold frames (katriyda, docs/ble-protocol.md 6.1): payload after the AD header
    ("lampsmart b7=30", 0x16, "f0083080ca68c56d1cad52615d1b02ce5b9c5e1129cfe96b3ce6", 0x10),
    ("lampsmart b7=30", 0x16, "f0083080ca68c56d1cad52615d2302ce5b9c5ea753cfe96b9072", 0x28),
    ("lampsmart b7=30", 0x16, "f0083080ca68c56d1cad52615d2a02ce5b8e6a0209cfe96b4162", 0x21),
    # ha-ble-adv tests/codecs/test_fanlamp.py: lampsmart_pro_v3/s2_1, _v1 and _vi1
    ("lampsmart b7=20", 0x03, "F0.08.20.82.FD.02.93.5C.89.FD.9B.F1.D8.DF.08.52.B2.EA.71.77.D7.69.3F.57.DE.AD", 0x28),
    ("lampsmart_v1", 0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.CC.AF.92.1D.2E.4A.1B.FC.EC.A1.F4.57.3E.64.04.58", 0x28),
    ("lampsmart_vi1", 0x03, "F9.08.49.13.F0.69.25.4E.31.51.BA.AE.25.02.99.C1.BA.7C.71.94.84.55.18.CA.EC.4C", 0x28),
    # ha-ble-adv tests/codecs/test_zhijia.py and test_zhimei.py
    ("zhijia_v0", 0xFF, "F9.08.49.89.E4.E1.A2.3E.6C.95.0B.58.C9.38.28.07", None),
    ("zhijia_v1", 0xFF, "F9.08.49.13.E1.2B.48.C3.33.4A.85.E5.C5.56.60.96.C4.A0.2C.89.BB.11.76.92.99.AA", None),
    ("zhijia_v1", 0xFF, "F9.08.49.13.E1.2B.48.C3.03.4A.85.D7.C5.54.60.96.C4.A0.2C.89.89.11.76.92.9C.7A", 0xA2),
    ("zhijia_v2", 0xFF, "22.9D.AB.CB.5F.CF.2F.FC.F3.5F.52.EC.4D.85.00.6E.87.99.F2.4A.5F.85.F6.9C.A9.19", None),
    ("zhijia_vr1", 0xFF, "F0.FF.CF.5E.EC.CF.CC.CF.30.EF.CE.6A.CC.CD.67.C9.EC.28.C9", None),
    ("zhiguang_v0", 0xFF, "F9.08.49.B2.CE.2C.91.3F.6D.94.0A.F2.FB.39.25.67", None),
    ("zhiguang_v1", 0xFF, "F9.08.49.E6.29.AF.D4.17.38.AC.51.33.11.82.8D.42.10.76.F8.C4.78.FC.C8.46.23.8E", None),
    ("zhiguang_v2", 0xFF, "22.9D.8D.36.4B.E9.0F.DA.D5.40.79.CA.69.A3.BF.5B.95.D5.D4.4A.5F.85.F6.9C.A9.19", None),
    ("zhiguang2_v2", 0xFF, "F90849B2CE2C581FB1B42A8F121967FD10111213141516171819", None),
]


def selftest():
    ok = True
    # FIPS-197 appendix C.1, and the CRC check value.
    kat = aes128_encrypt(bytes(range(16)), bytes.fromhex("00112233445566778899aabbccddeeff")).hex()
    ok &= kat == "69c4e0d86a7b0430d8cdb78070b4c55a"
    ok &= crc16_ccitt(b"123456789", 0xFFFF) == 0x29B1
    print(f"{'OK ' if ok else 'BAD'} AES-128 KAT and CRC-16/CCITT check value")
    for codec, ad_type, hexdata, cmd in SELFTEST:
        payload = bytes.fromhex(hexdata.replace(".", ""))
        hits = [r for _, dec in DECODERS if (r := dec(ad_type, payload))]
        good = len(hits) == 1 and hits[0]["codec"] == codec and (cmd is None or hits[0]["cmd"] == cmd)
        ok &= good
        got = ", ".join(f"{r['codec']} cmd={r['cmd']:02x} {r['name']} id={r['id']} args={r['args']}" for r in hits) or "nothing"
        print(f"{'OK ' if good else 'BAD'} {codec:<16} -> {got}")
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("capture", nargs="?")
    ap.add_argument("--near", type=int, help="also list undecoded adverts at least this loud (dBm)")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if not args.capture:
        ap.error("a capture file is needed")
    report(args.capture, args.near)
    return 0


if __name__ == "__main__":
    sys.exit(main())
