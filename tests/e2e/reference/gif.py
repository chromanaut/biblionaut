"""Decodes GIF files a second way, and shares no code with the firmware's
decoder (draw/gif.h).

It parses the whole file at once, decodes its codes with a table of whole
strings, and builds the screen a row at a time, by the rules in
docs/pictures.md (GIF).
"""

from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass, field

MOST_CODES = 4096


def gray_of(red: int, green: int, blue: int) -> int:
    return (77 * red + 150 * green + 29 * blue + 128) >> 8


@dataclass
class Reading:
    status: str = "ok"
    header: tuple[int, int, str, int] | None = None  # Width, height, version, and entries of the global table.
    rows: list[bytes] = field(default_factory=list)
    room: int = 0
    passed: int = 0
    header_bytes: int = 0  # The size of the header in the file.

    def crc(self) -> int:
        crc = 0
        for row in self.rows:
            crc = zlib.crc32(row, crc)
        return crc

    def line(self) -> str:
        """Returns the line that `bn-gif read` prints for this reading."""
        if self.header is None:
            return f"{self.status} {self.crc():08x} - - - - 0 0 {self.passed}"
        width, height, version, colours = self.header
        return (f"{self.status} {self.crc():08x} {width} {height} {version} {colours} {len(self.rows)} {self.room} "
                f"{self.passed}")


class Ended(Exception):
    """The file ends before decoding does."""


def read_gif(data: bytes, *, rows_wanted: bool = True, room: int | None = None) -> Reading:
    """Returns what GifReader should produce from `data`. With `rows_wanted`,
    GifReader has `room` bytes for its row (by default, what the picture needs)
    and whole tables. Without it, GifReader reads the header alone."""
    reading = Reading()
    pos = 0

    def take(count: int) -> bytes:
        nonlocal pos
        if len(data) - pos < count:
            raise Ended
        pos += count
        return data[pos - count:pos]

    try:
        signature = take(6)
    except Ended:
        reading.status, reading.header_bytes = "truncated", len(data)
        return reading
    if signature not in (b"GIF87a", b"GIF89a"):
        reading.status, reading.header_bytes = "not-gif", 6
        return reading
    try:
        width, height, packed, _, _ = struct.unpack("<HHBBB", take(7))
    except Ended:
        reading.status, reading.header_bytes = "truncated", len(data)
        return reading
    reading.header_bytes = 13
    if width == 0 or height == 0:
        reading.status = "bad-header"
        return reading
    reading.header = (width, height, signature[3:].decode(), 2 << (packed & 7) if packed & 0x80 else 0)
    reading.room = width
    if not rows_wanted:
        return reading
    if (room if room is not None else width) < width:
        reading.status = "no-room"
        return reading
    row = bytearray(b"\xff" * width)

    def give() -> bool:
        """Ends the current row, and returns whether the screen has more
        rows."""
        reading.rows.append(bytes(row))
        row[:] = b"\xff" * width
        return len(reading.rows) < height

    def table(entries: int) -> list[int]:
        colours = take(3 * entries)
        grays = [gray_of(*colours[i * 3:i * 3 + 3]) for i in range(entries)]
        return grays + [0] * (256 - entries)

    try:
        grays = table(2 << (packed & 7)) if packed & 0x80 else [0] * 256
        transparent, none = False, 0
        while True:
            kind = take(1)[0]
            if kind == 0x21:
                label = take(1)[0]
                if label == 0x01:
                    transparent = False
                first, taken = True, False
                while True:
                    length = take(1)[0]
                    if length == 0:
                        break
                    block = take(length)
                    if label == 0xF9 and first and length == 4:
                        transparent, none, taken = bool(block[0] & 1), block[3], True
                    first = False
                reading.passed += 0 if taken else 1
                continue
            if kind == 0x2C:
                left, top, image_width, image_height, image_packed = struct.unpack("<HHHHB", take(9))
                if image_packed & 0x40:
                    reading.status = "interlaced"
                    return reading
                if image_packed & 0x80:
                    grays = table(2 << (image_packed & 7))
                break
            reading.status = "no-image" if kind == 0x3B else "bad-block"
            return reading
        size = take(1)[0]
        if size < 2 or size > 8:
            reading.status = "bad-data"
            return reading
        if transparent:
            grays[none] = 255
        for _ in range(top):
            if not give():
                return reading
        if image_width and image_height:
            if not undo(take, size, left, image_width, image_width * image_height, grays, row, give, reading):
                return reading
        while give():
            pass
    except Ended:
        reading.status = "truncated"
    return reading


def undo(take, size: int, left: int, image_width: int, pixels: int, grays: list[int], row: bytearray, give,
         reading: Reading) -> bool:
    """Decodes the image's codes into the screen's rows. Returns True if every
    pixel arrived, and False if decoding failed, which sets the status, or the
    screen was complete first. It converts a whole row of the image to gray in
    one step, through a table of 256 grays."""
    block = b""
    at = 0
    bits = 0
    count = 0

    def code(width: int) -> int:
        nonlocal block, at, bits, count
        while count < width:
            if at == len(block):
                length = take(1)[0]
                if length == 0:
                    raise Ended
                block, at = take(length), 0
            bits |= block[at] << count
            at += 1
            count += 8
        value = bits & ((1 << width) - 1)
        bits >>= width
        count -= width
        return value

    clear = 1 << size
    strings: list[bytes] = []

    def reset() -> None:
        strings[:] = [bytes([i]) for i in range(clear)] + [b"", b""]

    reset()
    gray = bytes(grays)
    shown = max(0, min(image_width, len(row) - left))  # How many pixels of a row of the image are on the screen.
    pending = bytearray()  # The indices of the current row of the image.
    width = size + 1
    previous: bytes | None = None
    done = 0
    while done < pixels:
        value = code(width)
        if value == clear:
            reset()
            width, previous = size + 1, None
            continue
        if value == clear + 1:
            reading.status = "truncated"
            return False
        if previous is None:
            if value > clear:
                reading.status = "bad-data"
                return False
            string = strings[value]
        elif value < len(strings):
            string = strings[value]
            if len(strings) < MOST_CODES:
                strings.append(previous + string[:1])
        elif value == len(strings) and len(strings) < MOST_CODES:
            string = previous + previous[:1]
            strings.append(string)
        else:
            reading.status = "bad-data"
            return False
        if len(strings) == 1 << width and width < 12:
            width += 1
        previous = string
        string = string[:pixels - done]
        done += len(string)
        pending += string
        while len(pending) >= image_width:
            if shown:
                row[left:left + shown] = pending[:shown].translate(gray)
            del pending[:image_width]
            if not give():
                return False
    return True
