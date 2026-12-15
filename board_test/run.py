#!/usr/bin/env python3
"""Restart the board_test firmware, print its results and save its pictures.

Usage: uv run --with pyserial board_test/run.py PORT [OUTPUT_DIRECTORY]
"""
import base64
import re
import sys
import time
import zlib
from pathlib import Path

import serial

HEADER = re.compile(r"<<<JPEG (\w+) (\d+) (\d+) (\d+) ([0-9a-f]{8})")
TIMEOUT_S = 300


def save(header, lines, directory):
    name, size, width, height, crc = header.groups()
    data = base64.b64decode("".join(lines))
    if len(data) != int(size) or zlib.crc32(data) != int(crc, 16):
        print(f"RESULT FAIL Picture: {name} was damaged in transfer")
        return False
    path = directory / f"{name}.jpg"
    path.write_bytes(data)
    print(f"Saved {path}: {width}x{height}, {size} bytes")
    return True


def main():
    directory = Path(sys.argv[2] if len(sys.argv) > 2 else ".")
    deadline = time.monotonic() + TIMEOUT_S
    started, failed, header, lines = False, False, None, []

    with serial.Serial(sys.argv[1], 115200, timeout=1) as ser:
        ser.dtr = False
        ser.rts = True
        time.sleep(0.2)
        ser.rts = False
        while time.monotonic() < deadline:
            text = ser.readline().decode("ascii", "replace").strip()
            if text == "TESTS START":
                if started:
                    sys.exit("FAILED: the board restarted during the tests")
                started = True
            elif text == "TESTS DONE":
                sys.exit("FAILED" if failed else 0)
            elif match := HEADER.search(text):
                header, lines = match, []
            elif header and text == ">>>END":
                failed |= not save(header, lines, directory)
                header = None
            elif header:
                lines.append(text)
            elif re.search(r"RESULT |Guru|abort|panic|assert|Brownout|E \(", text):
                print(text, flush=True)
                failed |= text.startswith("RESULT FAIL")
    sys.exit("FAILED: timeout")


if __name__ == "__main__":
    main()
