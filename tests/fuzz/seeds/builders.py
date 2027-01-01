"""Builders for what the seeds of more than one target contain: ZIP files, parts
of GIF files, and glyph outlines."""

from __future__ import annotations

import random
import struct
import zlib

from .registry import deflate


class Zip:
    """Builds a ZIP file field by field, so that a seed can record false values."""

    def __init__(self) -> None:
        self.data = b""
        self.records: list[bytes] = []

    def add(
        self,
        name: str,
        contents: bytes,
        *,
        deflated: bool = False,
        descriptor: bool = False,
        extra: bytes = b"",
        comment: bytes = b"",
        method: int | None = None,
        flags: int = 0,
        crc: int | None = None,
        size: int | None = None,
    ) -> None:
        """Adds an entry. `crc` and `size`, if given, replace the true checksum
        and size of the contents in the fields of the file."""
        stored = deflate(contents) if deflated else contents
        method = (8 if deflated else 0) if method is None else method
        flags |= 0x0008 if descriptor else 0
        crc = zlib.crc32(contents) if crc is None else crc
        size = len(contents) if size is None else size
        encoded = name.encode()
        sizes = (0, 0, 0) if descriptor else (crc, len(stored), size)
        offset = len(self.data)
        self.data += struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, flags, method, 0, 0x21, *sizes, len(encoded), len(extra))
        self.data += encoded + extra + stored
        if descriptor:
            self.data += struct.pack("<IIII", 0x08074B50, crc, len(stored), size)
        self.records.append(
            struct.pack(
                "<IHHHHHHIIIHHHHHII",
                0x02014B50, 20, 20, flags, method, 0, 0x21, crc, len(stored), size,
                len(encoded), len(extra), len(comment), 0, 0, 0, offset,
            )
            + encoded + extra + comment
        )

    def finish(self, comment: bytes = b"", count: int | None = None) -> bytes:
        directory = b"".join(self.records)
        count = len(self.records) if count is None else count
        end = struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, count, count, len(directory), len(self.data), len(comment))
        return self.data + directory + end + comment


def gif_lzw(indices: bytes, size: int) -> bytes:
    """Returns `indices`, compressed with GIF's LZW in its simplest form: a
    clear code first, a clear code whenever the table is full, and the end code
    last."""
    clear, end = 1 << size, (1 << size) + 1
    width, next_code, table = size + 1, clear + 2, {}
    bits, count, out = 0, 0, bytearray()

    def put(code: int) -> None:
        nonlocal bits, count
        bits |= code << count
        count += width
        while count >= 8:
            out.append(bits & 0xFF)
            bits >>= 8
            count -= 8

    put(clear)
    current = indices[0]
    for pixel in indices[1:]:
        if (current, pixel) in table:
            current = table[(current, pixel)]
            continue
        put(current)
        if next_code < 4096:
            table[(current, pixel)] = next_code
            next_code += 1
            if next_code > (1 << width) and width < 12:
                width += 1
        else:
            put(clear)
            table, next_code, width = {}, clear + 2, size + 1
        current = pixel
    put(current)
    put(end)
    if count:
        out.append(bits & 0xFF)
    return bytes(out)


def gif_blocks(data: bytes, most: int = 255) -> bytes:
    return b"".join(bytes([len(data[at:at + most])]) + data[at:at + most] for at in range(0, len(data), most)) + b"\0"


def gif_table(entries: int, seed: int) -> bytes:
    return random.Random(seed).randbytes(3 * entries)


def gif_screen(width: int, height: int, entries: int = 0, seed: int = 0, version: bytes = b"89a") -> bytes:
    packed = 0 if entries == 0 else 0xF0 | (entries.bit_length() - 2)
    return b"GIF" + version + struct.pack("<HHBBB", width, height, packed, 0, 0) + (gif_table(entries, seed) if
                                                                                    entries else b"")


def gif_image(left: int, top: int, width: int, height: int, *, entries: int = 0, interlaced: bool = False,
              seed: int = 0) -> bytes:
    packed = (0x40 if interlaced else 0) | (0 if entries == 0 else 0x80 | (entries.bit_length() - 2))
    return b"\x2c" + struct.pack("<HHHHB", left, top, width, height, packed) + (gif_table(entries, seed) if entries
                                                                                   else b"")


def gif_control(transparent: bool, index: int) -> bytes:
    return b"\x21\xf9\x04" + bytes([1 if transparent else 0, 0, 0, index, 0])


def gif_indices(count: int, colours: int, seed: int) -> bytes:
    """Returns indices in runs, as in a picture."""
    rng = random.Random(seed)
    out, index = bytearray(), 0
    for _ in range(count):
        if rng.randrange(4) == 0:
            index = rng.randrange(colours)
        out.append(index)
    return bytes(out)


def outline_number(value: int) -> bytes:
    """Returns a number as an outline encodes it: seven bits per byte, lowest
    first, with the top bit set in every byte except the last."""
    out = bytearray()
    while value > 0x7F:
        out.append(0x80 | (value & 0x7F))
        value >>= 7
    out.append(value)
    return bytes(out)


def outline_bytes(contours: list[list[tuple[int, int, int]]]) -> bytes:
    """Returns an outline (draw/outline.h). Each contour is a list of points (x,
    y, kind). The kind is 0 for a point on the curve, 1 for a quadratic control
    point, and 2 for a cubic one."""
    folded = lambda value: value * 2 if value >= 0 else -value * 2 - 1  # noqa: E731
    out = bytearray(outline_number(len(contours)))
    x = y = 0
    for contour in contours:
        out += outline_number(len(contour))
        for px, py, kind in contour:
            out += outline_number((folded(px - x) << 2) | kind) + outline_number(folded(py - y))
            x, y = px, py
    return bytes(out)
