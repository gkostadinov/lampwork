# SPDX-License-Identifier: Apache-2.0
"""The runner's PNGs made small enough to hand an agent: read back, deflated properly, halved when still too big.

The runner writes its PNGs with stored (uncompressed) deflate blocks, so a 6-capture contact sheet is about 1.2 MB;
the same pixels compressed are about 40 KB. Only the runner's kind of PNG (8-bit RGB, not interlaced) is read.
"""

from __future__ import annotations

import struct
import zlib
from pathlib import Path
from typing import List, Optional, Tuple

SIGNATURE = b"\x89PNG\r\n\x1a\n"
MAX_BYTES = 400 * 1024  # an image block's PNG at most (before base64)
MIN_SIDE = 160  # never halved below this


class PngError(Exception):
    """A PNG this module doesn't read."""


def _chunks(data: bytes) -> List[Tuple[bytes, bytes]]:
    if not data.startswith(SIGNATURE):
        raise PngError("not a PNG")
    out, pos = [], len(SIGNATURE)
    while pos + 12 <= len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        kind = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        if len(body) != length:
            raise PngError("a chunk runs past the end")
        out.append((kind, body))
        pos += 12 + length
        if kind == b"IEND":
            break
    return out


def _unfilter(raw: bytes, width: int, height: int) -> List[bytes]:
    """The rows of an 8-bit RGB image, each row's filter undone (the runner writes filter 0; others are rare)."""
    stride = width * 3
    rows: List[bytes] = []
    prior = bytes(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, line = raw[start], bytearray(raw[start + 1 : start + 1 + stride])
        if kind == 1:
            for i in range(3, stride):
                line[i] = (line[i] + line[i - 3]) & 0xFF
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + prior[i]) & 0xFF
        elif kind == 3:
            for i in range(stride):
                left = line[i - 3] if i >= 3 else 0
                line[i] = (line[i] + ((left + prior[i]) >> 1)) & 0xFF
        elif kind == 4:
            for i in range(stride):
                a = line[i - 3] if i >= 3 else 0
                b, c = prior[i], prior[i - 3] if i >= 3 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
        elif kind != 0:
            raise PngError(f"row {y} has filter {kind}")
        rows.append(bytes(line))
        prior = rows[-1]
    return rows


def read_rgb(path: Path) -> Tuple[int, int, List[bytes]]:
    """An 8-bit RGB PNG's width, height and rows of pixels."""
    chunks = _chunks(path.read_bytes())
    if not chunks or chunks[0][0] != b"IHDR":
        raise PngError("no IHDR first")
    width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", chunks[0][1][:13])
    if (depth, color, interlace) != (8, 2, 0):
        raise PngError(f"depth {depth}, colour type {color}, interlace {interlace}: only 8-bit RGB is read")
    raw = zlib.decompress(b"".join(body for kind, body in chunks if kind == b"IDAT"))
    if len(raw) != height * (width * 3 + 1):
        raise PngError("the pixel data's size doesn't match IHDR")
    return width, height, _unfilter(raw, width, height)


def _chunk(kind: bytes, body: bytes) -> bytes:
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)


def write_rgb(width: int, height: int, rows: List[bytes]) -> bytes:
    """An 8-bit RGB PNG (filter 0 on every row: these flat-shaded frames deflate well without one)."""
    raw = b"".join(b"\x00" + r for r in rows)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return SIGNATURE + _chunk(b"IHDR", ihdr) + _chunk(b"IDAT", zlib.compress(raw, 9)) + _chunk(b"IEND", b"")


def halve(width: int, height: int, rows: List[bytes]) -> Tuple[int, int, List[bytes]]:
    """The image at half its width and height, each pixel the mean of four."""
    w, h = width // 2, height // 2
    out: List[bytes] = []
    for y in range(h):
        a, b = rows[2 * y], rows[2 * y + 1]
        line = bytearray(w * 3)
        for x in range(w):
            i = 6 * x
            for k in range(3):
                line[3 * x + k] = (a[i + k] + a[i + 3 + k] + b[i + k] + b[i + 3 + k] + 2) >> 2
        out.append(bytes(line))
    return w, h, out


def small_png(path: Path, max_bytes: int = MAX_BYTES) -> Optional[bytes]:
    """The PNG at path compressed (and halved while it is over max_bytes), or None when it can't be read."""
    try:
        width, height, rows = read_rgb(path)
    except (OSError, PngError, zlib.error, struct.error):
        return None
    png = write_rgb(width, height, rows)
    while len(png) > max_bytes and min(width, height) // 2 >= MIN_SIDE:
        width, height, rows = halve(width, height, rows)
        png = write_rgb(width, height, rows)
    return png if len(png) <= max_bytes else None
