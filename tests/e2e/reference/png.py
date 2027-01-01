"""Decodes PNG files a second way, and shares no code with the firmware's
decoder (draw/png.h).

It parses the whole file at once, decompresses its data with Python's zlib, and
undoes its filters and converts its pixels to gray a row at a time, by the rules
in docs/pictures.md (PNG).
"""

from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass, field

SIGNATURE = b"\x89PNG\r\n\x1a\x0a"
LONGEST_CHUNK = 0x7FFFFFFF
MOST_EMPTY_IN_A_ROW = 2
# The most bytes of a row that PngReader reads at a time. Its memory for rows
# holds one row and this many bytes more.
ROW_PIECE = 1024
# The most memory that bn-png provides PngReader for rows. A bitmap that needs
# more ends with no-room.
MOST_ROOM = 268435456
SAMPLES = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
NAMES = {0: "gray", 2: "rgb", 3: "palette", 4: "gray+alpha", 6: "rgba"}
DEPTHS = {0: (1, 2, 4, 8, 16), 2: (8, 16), 3: (1, 2, 4, 8), 4: (8, 16), 6: (8, 16)}


def gray_of(red: int, green: int, blue: int) -> int:
    return (77 * red + 150 * green + 29 * blue + 128) >> 8


def over_white(gray: int, alpha: int) -> int:
    return (2 * (gray * alpha + 255 * (255 - alpha)) + 255) // 510


@dataclass
class Reading:
    status: str = "ok"
    header: tuple[int, int, str, int] | None = None  # Width, height, kind, depth.
    interlaced: bool = False
    rows: list[bytes] = field(default_factory=list)
    room: int = 0
    passed: int = 0
    bad: int = 0
    # Whether the point where decoding stops is certain. If it is not, PngReader
    # may stop at the same point or later, with more rows.
    exact: bool = True
    # Whether the status is certain although the point is not. After its last
    # row, PngReader reads the rest of the data. So if the data before a faulty
    # chunk holds every row, PngReader reports that chunk's fault, unless the
    # firmware's inflater rejects the stream earlier.
    status_known: bool = False
    header_bytes: int = 0  # The size of the header in the file.

    def agrees_with_chunk_failure(self, line: str) -> bool:
        """Returns whether a line from bn-png agrees with a known chunk
        failure."""
        if not self.status_known:
            return True
        fields = line.split()
        # The firmware's inflater may reject a long run of empty blocks before
        # the last row. Once PngReader has returned every row, it must report
        # the chunk's fault.
        return fields[0] == self.status or (fields[0] == "bad-data" and int(fields[6]) < len(self.rows))

    def crc(self) -> int:
        crc = 0
        for row in self.rows:
            crc = zlib.crc32(row, crc)
        return crc

    def line(self) -> str:
        """Returns the line that `bn-png read` prints for this reading."""
        if self.header is None:
            return f"{self.status} {self.crc():08x} - - - - 0 0 {self.passed} {self.bad}"
        width, height, kind, depth = self.header
        return (f"{self.status} {self.crc():08x} {width} {height} {kind} {depth} {len(self.rows)} {self.room} "
                f"{self.passed} {self.bad}")


def is_name(name: bytes) -> bool:
    return all(65 <= letter <= 90 or 97 <= letter <= 122 for letter in name)


_MASKS: dict[int, tuple[int, int]] = {}


def add_bytes(row: bytes, above: bytes) -> bytes:
    """Returns each byte of `row` plus the corresponding byte of `above`, modulo
    256.

    It adds the rows as two integers. It adds the low seven bits of each byte,
    which leaves room for their carry, and handles the top bit separately, so
    that nothing carries from one byte into the next.
    """
    size = len(row)
    if size not in _MASKS:
        _MASKS[size] = (int.from_bytes(b"\x7f" * size, "big"), int.from_bytes(b"\x80" * size, "big"))
    low, high = _MASKS[size]
    a = int.from_bytes(row, "big")
    b = int.from_bytes(above, "big")
    return (((a & low) + (b & low)) ^ ((a ^ b) & high)).to_bytes(size, "big")


def unfilter(kind: int, row: bytes, above: bytes, back: int) -> bytes:
    if kind == 0:
        return row
    if kind == 2:
        return add_bytes(row, above)
    out = bytearray(row)
    size = len(out)
    if kind == 1:
        for at in range(back, size):
            out[at] = (out[at] + out[at - back]) & 255
    elif kind == 3:
        for at in range(size):
            left = out[at - back] if at >= back else 0
            out[at] = (out[at] + ((left + above[at]) >> 1)) & 255
    else:
        for at in range(size):
            left = out[at - back] if at >= back else 0
            up = above[at]
            corner = above[at - back] if at >= back else 0
            guess = left + up - corner
            to_left, to_up, to_corner = abs(guess - left), abs(guess - up), abs(guess - corner)
            if to_left <= to_up and to_left <= to_corner:
                predicted = left
            elif to_up <= to_corner:
                predicted = up
            else:
                predicted = corner
            out[at] = (out[at] + predicted) & 255
    return bytes(out)


def samples(row: bytes, depth: int, count: int) -> list[int]:
    """Returns the first `count` samples of a row whose samples have fewer than
    8 bits."""
    per_byte = 8 // depth
    mask = (1 << depth) - 1
    shifts = [8 - depth * (i + 1) for i in range(per_byte)]
    values = [(byte >> shift) & mask for byte in row for shift in shifts]
    return values[:count]


class Picture:
    """What the decoder knows about a PNG after its header, and the palette and
    the transparent color from later chunks."""

    def __init__(self, width: int, height: int, depth: int, colour: int):
        self.width, self.height, self.depth, self.colour = width, height, depth, colour
        self.stride = (width * SAMPLES[colour] * depth + 7) // 8
        self.back = max(1, SAMPLES[colour] * depth // 8)
        self.palette = bytearray(256)  # As grays, with their alphas applied.
        self.entries = 0
        self.key: tuple[int, ...] | None = None

    def gray(self, row: bytes) -> bytes:
        width, depth, colour, key = self.width, self.depth, self.colour, self.key
        if colour == 0:
            if depth == 16:
                if key is None:
                    return row[0::2][:width]
                return bytes(255 if (row[2 * x] << 8 | row[2 * x + 1]) == key[0] else row[2 * x] for x in range(width))
            if depth == 8:
                if key is None:
                    return row[:width]
                table = bytearray(range(256))
                if key[0] < 256:
                    table[key[0]] = 255
                return row[:width].translate(table)
            stretch = 255 // ((1 << depth) - 1)
            table = bytes(255 if key is not None and value == key[0] else (value * stretch) & 255
                          for value in range(256))
            return bytes(samples(row, depth, width)).translate(table)
        if colour == 2:
            if depth == 16:
                out = bytearray()
                for x in range(width):
                    pixel = row[6 * x:6 * x + 6]
                    whole = struct.unpack(">3H", pixel)
                    out.append(255 if key is not None and whole == key else gray_of(pixel[0], pixel[2], pixel[4]))
                return bytes(out)
            if key is None:
                return bytes(gray_of(r, g, b) for r, g, b in zip(row[0::3], row[1::3], row[2::3]))
            return bytes(255 if (r, g, b) == key else gray_of(r, g, b) for r, g, b in zip(row[0::3], row[1::3], row[2::3]))
        if colour == 3:
            indices = row[:width] if depth == 8 else bytes(samples(row, depth, width))
            return indices.translate(bytes(self.palette))
        if colour == 4:
            step = 2 if depth == 8 else 4
            return bytes(over_white(row[step * x], row[step * x + step // 2]) for x in range(width))
        step = 4 if depth == 8 else 8
        one = step // 4
        return bytes(over_white(gray_of(row[step * x], row[step * x + one], row[step * x + 2 * one]),
                                row[step * x + 3 * one]) for x in range(width))


def read_png(data: bytes, *, rows_wanted: bool = True) -> Reading:
    """Returns what PngReader should produce from `data`, by the rules that its
    header states."""
    reading = Reading()
    if len(data) < 8 or data[:8] != SIGNATURE:
        reading.status = "not-png"
        return reading
    pos = 8
    picture: Picture | None = None
    seen_palette = False
    seen_transparency = False
    while True:
        if pos + 8 > len(data):
            reading.status = "truncated"
            return reading
        length, name = struct.unpack(">I4s", data[pos:pos + 8])
        if length > LONGEST_CHUNK or not is_name(name):
            reading.status = "bad-chunk" if picture else "bad-header"
            return reading
        if picture is None:
            if name != b"IHDR" or length != 13:
                reading.status = "bad-header"
                return reading
            kind = "header"
        elif name == b"IHDR":
            reading.status = "bad-chunk"
            return reading
        elif name == b"IDAT":
            if picture.colour == 3 and not seen_palette:
                reading.status = "no-palette"
                return reading
            return read_data(data, pos, picture, reading)
        elif name == b"IEND":
            reading.status = "truncated"
            return reading
        elif name == b"PLTE":
            if picture.colour != 3:
                kind = "other"
            elif seen_palette or length == 0 or length % 3 or length > 768:
                reading.status = "bad-chunk"
                return reading
            else:
                kind = "palette"
        elif name == b"tRNS":
            usable = not seen_transparency and (
                (picture.colour == 0 and length == 2) or (picture.colour == 2 and length == 6) or
                (picture.colour == 3 and seen_palette and length <= picture.entries))
            kind = "transparency" if usable else "other"
        elif 65 <= name[0] <= 90:
            reading.status = "unknown-chunk"
            return reading
        else:
            kind = "other"
        end = pos + 8 + length
        if end + 4 > len(data):
            reading.status = "truncated"
            return reading
        body = data[pos + 8:end]
        sound = zlib.crc32(name + body) == struct.unpack(">I", data[end:end + 4])[0]
        pos = end + 4
        if kind == "header":
            if not sound:
                reading.status = "bad-checksum"
                return reading
            width, height, depth, colour, compression, filtering, interlace = struct.unpack(">IIBBBBB", body)
            if (not 1 <= width <= LONGEST_CHUNK or not 1 <= height <= LONGEST_CHUNK or colour not in DEPTHS or
                    depth not in DEPTHS[colour] or compression or filtering or interlace > 1):
                reading.status = "bad-header"
                return reading
            picture = Picture(width, height, depth, colour)
            reading.header = (width, height, NAMES[colour], depth)
            reading.interlaced = interlace == 1
            reading.room = picture.stride + min(picture.stride + 1, ROW_PIECE)
            reading.header_bytes = pos
            if not rows_wanted:
                return reading
            if interlace:
                reading.status = "interlaced"
                return reading
            if reading.room > MOST_ROOM:
                reading.status = "no-room"
                return reading
        elif kind == "palette":
            if not sound:
                reading.status = "bad-checksum"
                return reading
            picture.entries = length // 3
            for entry in range(picture.entries):
                picture.palette[entry] = gray_of(*body[3 * entry:3 * entry + 3])
            seen_palette = True
        elif kind == "transparency" and sound:
            seen_transparency = True
            if picture.colour == 3:
                for entry, alpha in enumerate(body):
                    picture.palette[entry] = over_white(picture.palette[entry], alpha)
            else:
                picture.key = struct.unpack(f">{length // 2}H", body)
        else:
            reading.passed += 1
            reading.bad += 0 if sound else 1


def read_data(data: bytes, pos: int, picture: Picture, reading: Reading) -> Reading:
    # The data of consecutive IDAT chunks, up to the last of them, the end of
    # the file, or a faulty chunk.
    stream = bytearray()
    failure = None
    length = struct.unpack(">I", data[pos:pos + 4])[0]
    empty = 1 if length == 0 else 0
    while True:
        start = pos + 8
        stream += data[start:start + length]
        if start + length > len(data):
            break
        seam = data[start + length:start + length + 12]
        if len(seam) >= 4 and zlib.crc32(b"IDAT" + data[start:start + length]) != struct.unpack(">I", seam[:4])[0]:
            failure = "bad-checksum"
            break
        if len(seam) < 12 or seam[8:12] != b"IDAT":
            break
        pos = start + length + 4  # The next chunk's start.
        length = struct.unpack(">I", seam[4:8])[0]
        if length > LONGEST_CHUNK:
            failure = "bad-chunk"
            break
        empty = 0 if length else empty + 1
        if empty > MOST_EMPTY_IN_A_ROW:
            failure = "bad-data"
            break
    return decompress(bytes(stream), failure, picture, reading)


def decompress(stream: bytes, failure: str | None, picture: Picture, reading: Reading) -> Reading:
    # Past the end of the gathered data, decoding fails with the chunk's fault,
    # or with `truncated`. The point where it fails depends on how far ahead the
    # firmware's inflater has read, so a chunk's fault makes the result inexact.
    ended = failure or "truncated"
    if failure:
        reading.exact = False
    if len(stream) < 2:
        reading.status = ended
        return reading
    method, flags = stream[0], stream[1]
    if (method & 15) != 8 or (method >> 4) > 7 or ((method << 8) | flags) % 31 or flags & 0x20:
        reading.status = "bad-data"
        return reading
    # The rest is raw DEFLATE: the code above read the two bytes of the zlib
    # header, and this function ignores the Adler-32 at the end.
    inflater = zlib.decompressobj(-15)
    row_bytes = picture.stride + 1
    wanted = row_bytes * picture.height
    out = bytearray()
    at = 2
    zlib_failed = False
    try:
        while len(out) < wanted and not inflater.eof:
            if inflater.unconsumed_tail:
                piece = inflater.unconsumed_tail
            elif at < len(stream):
                piece = stream[at:at + 65536]
                at += len(piece)
            else:
                break
            out += inflater.decompress(piece, wanted - len(out))
    except zlib.error:
        # Python's zlib loses what the last piece produced before the fault, but
        # PngReader returns those rows, so the result is inexact.
        zlib_failed = True
        reading.exact = False
    above = bytes(picture.stride)
    for y in range(min(picture.height, len(out) // row_bytes)):
        kind = out[y * row_bytes]
        if kind > 4:
            reading.status = "bad-data"
            return reading
        row = unfilter(kind, bytes(out[y * row_bytes + 1:(y + 1) * row_bytes]), above, picture.back)
        reading.rows.append(picture.gray(row))
        above = row
    if len(reading.rows) == picture.height:
        reading.status = failure or "ok"
        reading.status_known = failure is not None
    elif zlib_failed:
        reading.status = "bad-data"
    else:
        reading.status = ended
    return reading
