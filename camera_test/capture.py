#!/usr/bin/env python3
"""Save one picture from the camera_test firmware.

Usage: uv run --with pyserial camera_test/capture.py PORT [OUTPUT.jpg]
"""
import base64
import re
import sys
import time
import zlib

import serial

HEADER = re.compile(r"<<<JPEG (\d+) (\d+) (\d+) ([0-9a-f]{8})")
TIMEOUT_S = 60


def main():
    port = sys.argv[1]
    output = sys.argv[2] if len(sys.argv) > 2 else "capture.jpg"
    deadline = time.monotonic() + TIMEOUT_S
    header, lines = None, []

    with serial.Serial(port, 115200, timeout=1) as ser:
        while time.monotonic() < deadline:
            text = ser.readline().decode("ascii", "replace").strip()
            match = HEADER.search(text)
            if match:
                header, lines = match, []
            elif header and text == ">>>END":
                size, width, height = (int(v) for v in header.groups()[:3])
                data = base64.b64decode("".join(lines))
                if len(data) != size or zlib.crc32(data) != int(header[4], 16):
                    print("Corrupt transfer, waiting for the next picture")
                    header = None
                    continue
                with open(output, "wb") as f:
                    f.write(data)
                print(f"Saved {output}: {width}x{height}, {size} bytes")
                return
            elif header:
                lines.append(text)
            elif text:
                print(text)
    sys.exit("No picture received")


if __name__ == "__main__":
    main()
