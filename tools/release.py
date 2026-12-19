#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Release files and the update source (standard library only).

  release.py assets --version 0.1.0 --build-dir ~/esp/build/lsb --out dist
      Copy the build's flash parts out of an ESP-IDF build directory under
      their release names (docs/firmware-update.md#release-files), plus
      lampsmartbridge32-<version>-<build>-flasher-args.json: ESP-IDF's
      flasher_args.json with the file names replaced by the release names,
      and lampsmartbridge32-<version>-<build>-factory.bin: every part merged
      into one image from flash offset 0, gaps filled with 0xFF, for a first
      install with esptool. The factory image covers nvs, so it erases the
      settings. The app must be signed and be the given version.

  release.py release-json --version 0.1.0 --assets DIR --repo OWNER/REPO
                          --notes FILE --out DIR/release.json
      The small file bridges read to find updates: a release in the shape of
      GitHub's API with the tag, the notes and only the app image, at its
      GitHub download address. Attached to the release.

  release.py site --assets DIR --base-url https://example.org/firmware/
                  --out _site/firmware
      The update source on the website, from a release's files: the app
      image under <out>/<version>/ and <out>/release.json, the release's
      own release.json with the image's address moved to the site's copy.

Offsets are never hardcoded here: they come from flasher_args.json.
"""

import argparse
import json
import os
import re
import shutil
import sys

PROJECT = "lampsmartbridge32"
# The one build, as CONFIG_LSB_OTA_BUILD names it: classic ESP32, 4 MB flash.
BUILD = "esp32-4mb"
CHIP = "esp32"
CHIP_ID = 0x0000

# flasher_args.json role -> release file suffix. The app has none: its name
# is the one bridges look for, fixed from the first release.
ROLES = (
    ("bootloader", "-bootloader"),
    ("partition-table", "-partition-table"),
    ("otadata", "-ota-data-initial"),
    ("app", ""),
)

VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$")
APP_DESC_MAGIC = 0xABCD5432
SIZES = {"1MB": 1, "2MB": 2, "4MB": 4, "8MB": 8, "16MB": 16}
# A signed ECDSA image: the unsigned image (a multiple of 16 bytes) plus a
# 68-byte signature block (CONFIG_SECURE_SIGNED_APPS_ECDSA_SCHEME).
ECDSA_BLOCK = 68


class Error(Exception):
    pass


def file_name(version, suffix, ext=".bin"):
    return "%s-%s-%s%s%s" % (PROJECT, version, BUILD, suffix, ext)


def app_name(version):
    return file_name(version, "")


def flasher_args_name(version):
    return file_name(version, "-flasher-args", ".json")


def factory_name(version):
    return file_name(version, "-factory")


def check_version(version):
    if not VERSION_RE.match(version or ""):
        raise Error("%r is not a version like 0.1.0" % version)


def load_json(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError) as e:
        raise Error("%s: %s" % (path, e))


def write_json(path, data):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2, ensure_ascii=False)
        f.write("\n")
    os.replace(tmp, path)


def parse_offset(value, where):
    try:
        return int(value, 0) if isinstance(value, str) else int(value)
    except ValueError:
        raise Error("%s: bad offset %r" % (where, value))


def app_desc(path):
    """(project name, version) from an app image's esp_app_desc_t."""
    with open(path, "rb") as f:
        head = f.read(0x20 + 0x30 + 32)
    if len(head) < 0x70 or head[0] != 0xE9:
        raise Error("%s: not an ESP image (no 0xE9 magic)" % path)
    if int.from_bytes(head[0x20:0x24], "little") != APP_DESC_MAGIC:
        raise Error("%s: not an app image" % path)
    # esp_app_desc_t: magic, secure_version, 2 reserved words, version[32], project_name[32]
    version = head[0x30:0x50].split(b"\0", 1)[0].decode("ascii", "replace")
    project = head[0x50:0x70].split(b"\0", 1)[0].decode("ascii", "replace")
    return project, version


def check_image(path, role):
    with open(path, "rb") as f:
        head = f.read(0x30)
    if len(head) < 0x30 or head[0] != 0xE9:
        raise Error("%s: not an ESP image (no 0xE9 magic)" % path)
    chip = head[12] | head[13] << 8
    if chip != CHIP_ID:
        raise Error("%s: image is for chip ID %d, expected %d" % (path, chip, CHIP_ID))
    is_app = int.from_bytes(head[0x20:0x24], "little") == APP_DESC_MAGIC
    if is_app != (role == "app"):
        raise Error("%s: expected %s image" % (path, "an app" if role == "app" else "a bootloader"))


def check_partition_table(path):
    with open(path, "rb") as f:
        if f.read(2) != b"\xaa\x50":
            raise Error("%s: not a partition table" % path)


def read_parts(args, base, where):
    """[(role, offset, path)] from a flasher_args.json, sorted by offset."""
    parts = []
    for role, _ in ROLES:
        entry = args.get(role)
        if not isinstance(entry, dict) or "offset" not in entry or "file" not in entry:
            raise Error("%s: no %r entry" % (where, role))
        if str(entry.get("encrypted", "false")).lower() != "false":
            raise Error("%s: %s is encrypted" % (where, role))
        path = os.path.normpath(os.path.join(base, entry["file"]))
        if not os.path.isfile(path):
            raise Error("%s: %s file missing: %s" % (where, role, path))
        parts.append((role, parse_offset(entry["offset"], where), path))
    named = {os.path.normpath(os.path.join(base, f)) for f in (args.get("flash_files") or {}).values()}
    extra = sorted(named - {p for _, _, p in parts})
    if extra:
        raise Error("%s: flash_files has parts the release doesn't name: %s" % (where, ", ".join(extra)))
    found = (args.get("extra_esptool_args") or {}).get("chip")
    if found != CHIP:
        raise Error("%s: built for %r, not %r" % (where, found, CHIP))
    size = (args.get("flash_settings") or {}).get("flash_size", "")
    if size not in SIZES:
        raise Error("%s: unknown flash_size %r" % (where, size))
    parts.sort(key=lambda p: p[1])
    for (role, off, path), nxt in zip(parts, parts[1:] + [(None, SIZES[size] << 20, None)]):
        end = off + os.path.getsize(path)
        if end > nxt[1]:
            raise Error("%s: %s (0x%x-0x%x) runs into %s at 0x%x"
                        % (where, role, off, end, nxt[0] or "the end of flash", nxt[1]))
    for role, _, path in parts:
        if role == "partition-table":
            check_partition_table(path)
        elif role != "otadata":
            check_image(path, role)
    return parts


def write_factory(parts, dest):
    end = max(off + os.path.getsize(path) for _, off, path in parts)
    image = bytearray(b"\xff" * end)
    for _, off, path in parts:
        with open(path, "rb") as f:
            data = f.read()
        image[off:off + len(data)] = data
    tmp = dest + ".tmp"
    with open(tmp, "wb") as f:
        f.write(image)
    os.replace(tmp, dest)
    print("wrote %s (%d bytes, from 0x0)" % (dest, end))


def cmd_assets(opts):
    version = opts.version
    check_version(version)
    src = os.path.join(opts.build_dir, "flasher_args.json")
    args = load_json(src)
    parts = read_parts(args, opts.build_dir, src)
    app = [p for r, _, p in parts if r == "app"][0]
    if "unsigned" in os.path.basename(app):
        raise Error("%s: the app part is the unsigned image" % src)
    if os.path.getsize(app) % 16 != ECDSA_BLOCK % 16:
        raise Error("%s: doesn't end in an ECDSA signature block" % app)
    project, found = app_desc(app)
    if project != PROJECT or found != version:
        raise Error("%s: is %s %s, expected %s %s" % (app, project, found, PROJECT, version))

    os.makedirs(opts.out, exist_ok=True)
    out = dict(args)
    files = {}
    for role, suffix in ROLES:
        name = file_name(version, suffix)
        path = [p for r, _, p in parts if r == role][0]
        shutil.copyfile(path, os.path.join(opts.out, name))
        out[role] = dict(args[role], file=name)
        files[args[role]["offset"]] = name
        print("  %-8s %s  <- %s" % (args[role]["offset"], name, os.path.relpath(path, opts.build_dir)))
    out["flash_files"] = files
    dest = os.path.join(opts.out, flasher_args_name(version))
    write_json(dest, out)
    print("wrote", dest)
    write_factory(read_parts(out, opts.out, dest), os.path.join(opts.out, factory_name(version)))


def cmd_release_json(opts):
    version = opts.version
    check_version(version)
    if not re.match(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$", opts.repo or ""):
        raise Error("--repo: OWNER/REPO, not %r" % opts.repo)
    name = app_name(version)
    path = os.path.join(opts.assets, name)
    if not os.path.isfile(path):
        raise Error("%s: missing" % path)
    with open(opts.notes, "r", encoding="utf-8") as f:
        notes = f.read()
    data = {
        "tag_name": version,
        "name": version,
        "body": notes,
        "assets": [{
            "name": name,
            "browser_download_url": "https://github.com/%s/releases/download/%s/%s" % (opts.repo, version, name),
            "size": os.path.getsize(path),
        }],
    }
    os.makedirs(os.path.dirname(os.path.abspath(opts.out)), exist_ok=True)
    write_json(opts.out, data)
    print("wrote", opts.out)


def cmd_site(opts):
    if not opts.base_url.startswith("https://") or not opts.base_url.endswith("/"):
        raise Error("--base-url: an https:// address ending in /, not %r" % opts.base_url)
    rel = load_json(os.path.join(opts.assets, "release.json"))
    version = rel.get("tag_name", "")
    check_version(version)
    name = app_name(version)
    assets = [a for a in rel.get("assets", []) if a.get("name") == name]
    if len(assets) != 1:
        raise Error("release.json: no single %s" % name)
    src = os.path.join(opts.assets, name)
    if not os.path.isfile(src) or os.path.getsize(src) != assets[0].get("size"):
        raise Error("%s: missing, or not the size release.json gives" % src)
    project, found = app_desc(src)
    if project != PROJECT or found != version:
        raise Error("%s: is %s %s, expected %s %s" % (src, project, found, PROJECT, version))
    dest = os.path.join(opts.out, version)
    os.makedirs(dest, exist_ok=True)
    shutil.copyfile(src, os.path.join(dest, name))
    assets[0]["browser_download_url"] = "%s%s/%s" % (opts.base_url, version, name)
    rel["assets"] = assets
    write_json(os.path.join(opts.out, "release.json"), rel)
    print("wrote %s/release.json and %s/%s" % (opts.out, version, name))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("assets", help="stage the release files from a build directory")
    a.add_argument("--version", required=True)
    a.add_argument("--build-dir", required=True)
    a.add_argument("--out", required=True)
    r = sub.add_parser("release-json", help="write the release.json attached to a release")
    r.add_argument("--version", required=True)
    r.add_argument("--assets", required=True)
    r.add_argument("--repo", required=True)
    r.add_argument("--notes", required=True)
    r.add_argument("--out", required=True)
    s = sub.add_parser("site", help="lay out the website's update source from a release")
    s.add_argument("--assets", required=True)
    s.add_argument("--base-url", required=True)
    s.add_argument("--out", required=True)
    opts = ap.parse_args(argv)
    try:
        {"assets": cmd_assets, "release-json": cmd_release_json, "site": cmd_site}[opts.cmd](opts)
    except Error as e:
        sys.exit("release.py: %s" % e)


if __name__ == "__main__":
    main()
