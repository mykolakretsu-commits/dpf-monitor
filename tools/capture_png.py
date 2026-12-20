#!/usr/bin/env python3
"""Convert the host renderer's fixed RGB PPM captures to PNG using the stdlib."""
import pathlib
import struct
import sys
import zlib


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


for capture in pathlib.Path(sys.argv[1]).glob("*.ppm"):
    raw = capture.read_bytes()
    header = b"P6\n480 480\n255\n"
    if not raw.startswith(header) or len(raw) != len(header) + 480 * 480 * 3:
        raise ValueError(f"Unexpected renderer capture: {capture}")
    pixels = raw[len(header):]
    rows = b"".join(b"\0" + pixels[y * 1440:(y + 1) * 1440] for y in range(480))
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 480, 480, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))
    capture.with_suffix(".png").write_bytes(png)
