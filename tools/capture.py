#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record the capture firmware's serial output (tools/scanner) to a file.

    python3 tools/capture.py --port /dev/cu.usbserial-XXXX --out capture.log --seconds 600

Each line gets the computer's time in front. Needs pyserial, which ESP-IDF's
Python environment has. The port is opened without touching DTR and RTS, so
the board keeps running instead of resetting into the bootloader.
"""

import argparse
import sys
import time

import serial


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", required=True)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out", required=True, help="log file, appended to")
    ap.add_argument("--seconds", type=float, default=0, help="stop after this long (0: never)")
    args = ap.parse_args()

    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.timeout = 0.5
    port.dtr = False
    port.rts = False
    port.open()

    end = time.monotonic() + args.seconds if args.seconds > 0 else None
    pending = b""
    with open(args.out, "a", encoding="utf-8") as out:
        while end is None or time.monotonic() < end:
            pending += port.read(4096)
            *lines, pending = pending.split(b"\n")
            for raw in lines:
                now = time.time()
                stamp = time.strftime("%H:%M:%S", time.localtime(now)) + f".{int(now * 1000) % 1000:03d}"
                out.write(f"{stamp} {raw.decode('utf-8', 'replace').rstrip()}\n")
            out.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
