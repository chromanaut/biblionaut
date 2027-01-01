"""Decodes JPEG files a second way, and shares no code with the firmware's
decoder (draw/jpeg.h).

It parses the whole file at once by the rules in docs/pictures.md (JPEG),
decodes the coded data one symbol at a time, and turns Y's blocks back into
pixels. At an eighth of the size, each pixel is a block's average. This module
computes it in integers, as the firmware's decoder does, and the two must agree
byte for byte. At larger sizes, it turns each block into pixels in floating point by
T.81's inverse transform. At a half or a quarter, each pixel is the average of
the pixels that it represents. Every pixel that the firmware's decoder returns
must be within one gray level of this module's.

If the firmware's decoder has a progressive JPEG in a file that it can read at
any position, it reads every scan that holds Y, all in step, a block at a time.
This module also reads each of those scans, but decodes them over the whole
image, one after another, into every block's coefficients. It turns the blocks
into pixels at the end. It can also read a progressive JPEG by its first scan
alone, as the firmware's decoder does when it reads one from a source.
"""

from __future__ import annotations

import math
import struct
import zlib
from dataclasses import dataclass, field

# The position of each coefficient in its block, in the order in which the file
# codes them.
NATURAL = (0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7,
           14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46,
           53, 60, 61, 54, 47, 55, 62, 63)
# The frame headers: every marker from 0xC0 to 0xCF except the Huffman tables,
# JPG, and the arithmetic conditioning.
FRAMES = frozenset(range(0xC0, 0xD0)) - {0xC4, 0xC8, 0xCC}
PROGRESSIVE_FRAMES = frozenset((0xC2, 0xC6, 0xCA, 0xCE))
READ_FRAMES = frozenset((0xC0, 0xC1, 0xC2))
# The limits of the JPEG reader (draw/jpeg.h, draw/src/jpeg.cpp): the fill bytes
# allowed before a marker in coded data, the bounds to which it clamps a
# dequantized coefficient and an average, and how much it reads from its source
# at a time.
MOST_FILL = 16
MOST_COEFFICIENT = 16383
MOST_AVERAGE = 32767
INPUT_BYTES = 512
# The most scans of a progressive JPEG that the JPEG reader decodes.
MOST_SCANS = 16
# The most memory that bn-jpeg provides the JPEG reader for rows. A bitmap that
# needs more fails with no-room.
MOST_ROOM = 268435456
KINDS = {(1, 1): "4:4:4", (2, 1): "4:2:2", (2, 2): "4:2:0", (1, 2): "4:4:0", (4, 1): "4:1:1"}


def clamp(value: int, most: int) -> int:
    return -most if value < -most else most if value > most else value


@dataclass
class Reading:
    status: str = "ok"
    header: tuple[int, int, str] | None = None  # Width, height, kind.
    reduction: int = 1  # The reduction used.
    # The rows decoded: bytes at an eighth, and at any other reduction lists of
    # floating-point numbers, before rounding.
    rows: list = field(default_factory=list)
    room: int = 0
    passed: int = 0
    scans: int = 0
    junk: int = 0
    header_bytes: int = 0  # The offset of the header's end in the file.
    frame: Header | None = None  # The whole frame header, after it is read.
    # For a progressive JPEG read by every scan: the scans decoded, and the
    # scans left out although they hold Y.
    every_scan: bool = False
    decoded: int = 0
    left_out: int = 0

    def crc(self) -> int:
        crc = 0
        for row in self.rows:
            crc = zlib.crc32(row, crc)
        return crc

    def line(self, *, with_crc: bool = True) -> str:
        """Returns the line that `bn-jpeg read` prints for this reading, with
        dashes for the checksum if it is not known."""
        crc = f"{self.crc():08x}" if with_crc or not self.rows else "--------"
        if self.header is None:
            return f"{self.status} {crc} - - - - 0 0 {self.passed} {self.scans} {self.junk}"
        width, height, kind = self.header
        line = (f"{self.status} {crc} {width} {height} {kind} {self.reduction} {len(self.rows)} {self.room} "
                f"{self.passed} {self.scans} {self.junk}")
        return f"{line} scans {self.decoded} {self.left_out}" if self.every_scan else line


@dataclass
class Header:
    width: int
    height: int
    components: int
    progressive: bool
    gray: tuple[int, int]
    colour: tuple[int, int]

    def kind(self) -> str:
        if self.components == 1:
            name = "gray"
        elif self.components != 3:
            return "cmyk" if self.components == 4 else "other"
        elif self.colour == (1, 1) and self.gray in KINDS:
            name = KINDS[self.gray]
        else:
            name = "ycbcr"
        return f"progressive-{name}" if self.progressive else name

    def taken(self, asked: int, every: bool = False) -> int:
        """Returns the reduction at which the JPEG is read. `every` is whether a
        progressive JPEG is read by every scan."""
        return 8 if self.progressive and not every else asked

    def size_at(self, asked: int, every: bool = False) -> tuple[int, int]:
        by = self.taken(asked, every)
        return (self.width + by - 1) // by, (self.height + by - 1) // by

    def room(self, asked: int, every: bool = False) -> int:
        across, down = self.gray
        if self.width == 0 or self.height == 0 or across == 0 or down == 0:
            return 0
        side = 8 // self.taken(asked, every)
        if self.components == 1:
            return (self.width + 7) // 8 * side * side
        if self.components != 3 or self.colour[0] > across or self.colour[1] > down:
            return 0
        units = (self.width + 8 * across - 1) // (8 * across)
        return units * across * side * down * side


def reduction_for(header: Header, width: int, height: int, every: bool = False) -> int:
    """Returns the reduction at which the firmware decodes a picture to show it
    at a given size. `every` is whether it reads a progressive JPEG by every
    scan."""
    if header.progressive and not every:
        return 8
    for reduction in (8, 4, 2):
        across, down = header.size_at(reduction, every)
        if across >= width and down >= height:
            return reduction
    return 1


class Table:
    """A table of Huffman codes. For each value that the next 16 bits can have,
    it holds the code at their start, as (length << 8) | value, or None."""

    def __init__(self, counts: bytes, values: bytes):
        self.lookup: list = [None] * 65536
        code = 0
        at = 0
        self.sound = True
        for length in range(1, 17):
            for _ in range(counts[length - 1]):
                first = code << (16 - length)
                span = 1 << (16 - length)
                if code < (1 << length):
                    self.lookup[first:first + span] = [(length << 8) | values[at]] * span
                code += 1
                at += 1
            # No code may be all ones.
            if counts[length - 1] and code >= (1 << length):
                self.sound = False
                return
            code <<= 1


def _data_run(data: bytes, pos: int) -> tuple[bytes, int, int]:
    """Reads a scan's coded data from `pos`. Returns its bytes without the 0
    after each 0xFF, the marker that ends it, and the position after the marker.
    The marker is 0 at the end of the file, and 0xFF if there are more fill
    bytes than the limit."""
    out = bytearray()
    end = len(data)
    while True:
        ff = data.find(b"\xff", pos)
        if ff < 0:
            out += data[pos:]
            return bytes(out), 0, end
        out += data[pos:ff]
        pos = ff + 1
        following = 0xFF
        more = True
        fill = 0
        while following == 0xFF and more and fill <= MOST_FILL:
            if pos < end:
                following = data[pos]
                pos += 1
            else:
                more = False
            fill += 1
        if not more:
            return bytes(out), 0, pos
        if following != 0:
            return bytes(out), following, pos
        out.append(0xFF)


class Bits:
    """The bits of one stretch of coded data. Past its end, they read as 0."""

    __slots__ = ("data", "at", "real", "marker", "after")

    def __init__(self, data: bytes, pos: int):
        run, self.marker, self.after = _data_run(data, pos)
        self.real = len(run) * 8
        # Enough 0 bytes past the end for a whole unit of blocks coded with the
        # longest codes.
        self.data = run + bytes(4096)
        self.at = 0

    def symbol(self, table: Table) -> int:
        at = self.at
        i = at >> 3
        window = int.from_bytes(self.data[i:i + 3], "big")
        entry = table.lookup[(window >> (8 - (at & 7))) & 0xFFFF]
        if entry is None:
            return -1
        self.at = at + (entry >> 8)
        return entry & 0xFF

    def value(self, count: int) -> int:
        """Reads `count` bits as a signed number, as T.81 F.2.2.1 decodes
        them."""
        if count == 0:
            return 0
        at = self.at
        i = at >> 3
        window = int.from_bytes(self.data[i:i + 3], "big")
        number = (window >> (24 - (at & 7) - count)) & ((1 << count) - 1)
        self.at = at + count
        if number < (1 << (count - 1)):
            number -= (1 << count) - 1
        return number

    def number(self, count: int) -> int:
        """Reads `count` bits, at most 16, as an unsigned number."""
        if count == 0:
            return 0
        at = self.at
        i = at >> 3
        window = int.from_bytes(self.data[i:i + 3], "big")
        self.at = at + count
        return (window >> (24 - (at & 7) - count)) & ((1 << count) - 1)


@dataclass
class Scan:
    """One scan of a progressive JPEG that is read by every scan."""
    pos: int  # The offset of its coded data.
    chosen: list[int]  # Its components.
    start: int
    end: int
    high: int
    low: int
    restart: int  # The restart interval in force at the scan.
    tables: list[Table]  # One for each component for averages, one for other coefficients, and none to refine averages.


def _transform_table(side: int) -> list[list[float]]:
    """Returns a table whose entry [u][X] is what frequency u contributes to
    pixel X of a block `side` pixels across, averaged over the pixels that X
    represents."""
    cells = 8 // side
    table = []
    for u in range(8):
        scale = (math.sqrt(0.5) if u == 0 else 1.0) / 2
        table.append([sum(scale * math.cos((2 * x + 1) * u * math.pi / 16) for x in range(X * cells, (X + 1) * cells))
                      / cells for X in range(side)])
    return table


TRANSFORMS = {side: _transform_table(side) for side in (8, 4, 2)}


class _Reader:
    """Reads one file."""

    def __init__(self, data: bytes, reduction: int, rows_wanted: bool, rows_given: int | None, scans: str,
                 scan_room: int | None):
        self.data = data
        self.asked = reduction
        self.rows_wanted = rows_wanted
        self.rows_given = rows_given  # The memory for rows, or None for what the JPEG needs.
        self.all_scans = scans == "all"
        self.scan_room = scan_room  # The memory for scans, or None for ample memory.
        self.every = False  # Whether this is a progressive JPEG that is read by every scan.
        self.averages_left_out = False  # Whether a scan left out holds the first bits of Y's averages.
        self.recorded: list[Scan] = []
        self.gray_steps: list[int] | None = None  # Y's quantization steps at the first recorded scan.
        self.reading = Reading()
        self.pos = 2
        self.frame_seen = False
        self.adobe = -1
        self.restart = 0
        self.tables: dict[tuple[int, int], Table] = {}
        self.steps: dict[int, list[int]] = {}
        self.header: Header | None = None
        self.components: list[list[int]] = []  # [id, across, down, table] of the first four components.

    def fail(self, status: str) -> Reading:
        self.reading.status = status
        return self.reading

    def take(self, count: int) -> bytes | None:
        if self.pos + count > len(self.data):
            return None
        piece = self.data[self.pos:self.pos + count]
        self.pos += count
        return piece

    def read(self) -> Reading:
        data = self.data
        if len(data) < 2 or data[0] != 0xFF or data[1] != 0xD8:
            return self.fail("not-jpeg")
        saw_ff = False
        while True:
            # Between segments: anything until a marker.
            if self.pos >= len(data):
                return self.ended("truncated" if self.frame_seen else "bad-header")
            byte = data[self.pos]
            self.pos += 1
            if not saw_ff:
                if byte == 0xFF:
                    saw_ff = True
                else:
                    self.reading.junk += 1
                continue
            if byte == 0xFF:
                continue
            saw_ff = False
            if byte == 0:
                self.reading.junk += 2
                continue
            done = self.marker(byte)
            if done is not None:
                return done

    def marker(self, marker: int) -> Reading | None:
        """Handles a marker and what follows it. Returns the reading if the
        marker ends it, and None otherwise."""
        while True:
            if marker == 0xD8:
                return self.fail("bad-marker")
            if marker == 0xD9:
                return self.ended("truncated" if self.frame_seen else "bad-header")
            if marker == 0x01 or 0xD0 <= marker <= 0xD7:
                self.reading.passed += 1
                return None
            length = self.take(2)
            if length is None:
                return self.ended("truncated")
            left = (length[0] << 8 | length[1]) - 2
            if left < 0:
                return self.fail("bad-marker")
            if marker in FRAMES:
                return self.frame(marker, left)
            if marker == 0xC4:
                return self.huffman(left)
            if marker == 0xDB:
                return self.quantization(left)
            if marker == 0xDD:
                if left != 2:
                    return self.fail("bad-marker")
                body = self.take(2)
                if body is None:
                    return self.fail("truncated")
                self.restart = body[0] << 8 | body[1]
                return None
            if marker == 0xDA:
                if not self.frame_seen:
                    return self.fail("bad-header")
                result = self.scan(left)
                if isinstance(result, int):
                    marker = result  # The marker after a skipped scan.
                    continue
                return result
            if marker == 0xEE and not self.frame_seen:
                if left >= 12:
                    body = self.take(12)
                    if body is None:
                        return self.fail("truncated")
                    if body[:5] == b"Adobe":
                        self.adobe = body[11]
                    left -= 12
            else:
                self.reading.passed += 1
            if self.take(left) is None:
                return self.fail("truncated")
            return None

    def ended(self, otherwise: str) -> Reading:
        """Ends the reading when the file has no more scans, with the end marker
        or without. Returns a progressive JPEG's rows from its recorded scans,
        or the failure `otherwise`."""
        if self.every:
            return self.every_scan()
        return self.fail(otherwise)

    def huffman(self, left: int) -> Reading | None:
        while left > 0:
            if left < 17:
                return self.fail("bad-table")
            head = self.take(17)
            if head is None:
                return self.fail("truncated")
            kind, number = head[0] >> 4, head[0] & 15
            if kind > 1 or number > 3:
                return self.fail("bad-table")
            total = sum(head[1:])
            if total > 256 or total > left - 17:
                return self.fail("bad-table")
            values = self.take(total)
            if values is None:
                return self.fail("truncated")
            table = Table(head[1:], values)
            if not table.sound:
                return self.fail("bad-table")
            self.tables[(kind, number)] = table
            left -= 17 + total
        return None

    def quantization(self, left: int) -> Reading | None:
        while left > 0:
            head = self.take(1)
            if head is None:
                return self.fail("truncated")
            precision, number = head[0] >> 4, head[0] & 15
            if precision > 1 or number > 3:
                return self.fail("bad-table")
            size = 64 if precision == 0 else 128
            if left - 1 < size:
                return self.fail("bad-table")
            body = self.take(size)
            if body is None:
                return self.fail("truncated")
            self.steps[number] = list(body) if precision == 0 else list(struct.unpack(">64H", body))
            left -= 1 + size
        return None

    def frame(self, marker: int, left: int) -> Reading | None:
        if self.frame_seen:
            return self.fail("bad-header")
        self.frame_seen = True
        if left < 6:
            return self.fail("bad-header")
        head = self.take(6)
        if head is None:
            return self.fail("truncated")
        precision, height, width, count = head[0], head[1] << 8 | head[2], head[3] << 8 | head[4], head[5]
        if count == 0 or left != 6 + 3 * count or width == 0:
            return self.fail("bad-header")
        for i in range(count):
            entry = self.take(3)
            if entry is None:
                return self.fail("truncated")
            across, down = entry[1] >> 4, entry[1] & 15
            if not 1 <= across <= 4 or not 1 <= down <= 4 or entry[2] > 3:
                return self.fail("bad-header")
            if i < 4:
                if any(component[0] == entry[0] for component in self.components):
                    return self.fail("bad-header")
                self.components.append([entry[0], across, down, entry[2], 0, 0])
        if precision not in (8, 12, 16):
            return self.fail("bad-header")
        first = self.components[0]
        colour = (self.components[1][1], self.components[1][2]) if count > 1 else (0, 0)
        self.header = header = Header(width, height, count, marker in PROGRESSIVE_FRAMES, (first[1], first[2]), colour)
        reading = self.reading
        reading.frame = header
        reading.header = (width, height, header.kind())
        self.every = reading.every_scan = self.all_scans and self.rows_wanted and header.progressive
        reading.reduction = header.taken(self.asked, self.every)
        reading.room = header.room(self.asked, self.every)
        reading.header_bytes = self.pos
        unsupported = marker not in READ_FRAMES or precision != 8 or height == 0 or count not in (1, 3)
        if count == 3:
            ids = [component[0] for component in self.components]
            unsupported = (unsupported or self.adobe == 0 or ids == [ord("R"), ord("G"), ord("B")] or
                           any(component[1] > first[1] or component[2] > first[2] for component in self.components[1:]))
        if unsupported:
            return self.fail("unsupported")
        if not self.rows_wanted:
            return reading
        memory = reading.room if self.rows_given is None else self.rows_given
        if reading.room > memory or memory > MOST_ROOM:
            return self.fail("no-room")
        # The JPEG reader needs room for a row of averages and for at least one
        # scan.
        if self.every and self.scan_room == 0:
            return self.fail("no-room")
        return None

    def scan(self, left: int) -> Reading | int | None:
        """Reads a scan's header, then decodes the scan or skips it. Returns the marker after a skipped scan."""
        if left < 1:
            return self.fail("bad-scan")
        head = self.take(1)
        if head is None:
            return self.fail("truncated")
        count = head[0]
        if not 1 <= count <= 4 or left != 4 + 2 * count:
            return self.fail("bad-scan")
        chosen: list[int] = []
        blocks = 0
        for _ in range(count):
            entry = self.take(2)
            if entry is None:
                return self.fail("truncated")
            found = [i for i, component in enumerate(self.components) if component[0] == entry[0]]
            if not found or entry[1] >> 4 > 3 or entry[1] & 15 > 3 or found[-1] in chosen:
                return self.fail("bad-scan")
            index = found[-1]
            chosen.append(index)
            self.components[index][4] = entry[1] >> 4
            self.components[index][5] = entry[1] & 15
            blocks += self.components[index][1] * self.components[index][2]
        tail = self.take(3)
        if tail is None:
            return self.fail("truncated")
        start, end, high, low = tail[0], tail[1], tail[2] >> 4, tail[2] & 15
        if count > 1 and blocks > 10:
            return self.fail("bad-scan")
        progressive = self.header.progressive
        if progressive and (start > end or end > 63 or (start == 0 and end != 0) or (start > 0 and count != 1) or
                            high > 13 or low > 13):
            return self.fail("bad-scan")
        if self.every:
            return self.record(chosen, start, end, high, low)
        if 0 not in chosen or (progressive and (start != 0 or high != 0)):
            self.reading.scans += 1
            return self.pass_scan()
        for index in chosen:
            component = self.components[index]
            if (0, component[4]) not in self.tables or (not progressive and (1, component[5]) not in self.tables):
                return self.fail("bad-scan")
        if self.components[0][3] not in self.steps:
            return self.fail("bad-scan")
        return self.rows(chosen, low if progressive else 0)

    def record(self, chosen: list[int], start: int, end: int, high: int, low: int) -> Reading | int:
        """Records a scan of a progressive JPEG that is read by every scan, or
        leaves the scan out, and skips its data."""
        reading = self.reading
        # At an eighth, a block needs only its average.
        if 0 not in chosen or (start > 0 and reading.reduction == 8):
            reading.scans += 1
            return self.pass_scan()
        if start > 0:
            needed = [(1, self.components[0][5])]
        elif high == 0:
            needed = [(0, self.components[index][4]) for index in chosen]
        else:
            needed = []
        if any(key not in self.tables for key in needed) or self.components[0][3] not in self.steps:
            return self.fail("bad-scan")
        if reading.left_out or reading.decoded == MOST_SCANS:
            reading.left_out += 1
            self.averages_left_out = self.averages_left_out or (start == 0 and high == 0)
            return self.pass_scan()
        if self.gray_steps is None:
            self.gray_steps = list(self.steps[self.components[0][3]])
        self.recorded.append(Scan(self.pos, list(chosen), start, end, high, low, self.restart,
                                  [self.tables[key] for key in needed]))
        reading.decoded += 1
        return self.pass_scan()

    def pass_scan(self) -> Reading | int:
        data = self.data
        saw_ff = False
        while True:
            if self.pos >= len(data):
                return self.ended("truncated")
            byte = data[self.pos]
            self.pos += 1
            if not saw_ff:
                saw_ff = byte == 0xFF
                continue
            if byte == 0xFF:
                continue
            saw_ff = False
            if byte == 0 or 0xD0 <= byte <= 0xD7:
                continue
            return byte

    def rows(self, chosen: list[int], successive: int) -> Reading:
        header = self.header
        reading = self.reading
        reduction = reading.reduction
        side = 8 // reduction
        progressive = header.progressive
        gray = self.components[0]
        interleaved = len(chosen) > 1
        if interleaved:
            across = (header.width + 8 * gray[1] - 1) // (8 * gray[1])
            width = across * gray[1] * side
            rows_per = gray[2] * side
        else:
            across = (header.width + 7) // 8
            width = across * side
            rows_per = side
        memory = reading.room if self.rows_given is None else self.rows_given
        if width * rows_per > memory:
            return self.fail("no-room")
        out_width, out_height = header.size_at(self.asked)
        steps = self.steps[gray[3]]
        transform = TRANSFORMS.get(side)
        # For each component of the scan: its index, its blocks across and down
        # in a unit, and its two tables.
        parts = []
        for index in chosen:
            component = self.components[index]
            ac = self.tables.get((1, component[5])) if not progressive else None
            parts.append((index, component[1] if interleaved else 1, component[2] if interleaved else 1,
                          self.tables[(0, component[4])], ac))
        last = [0, 0, 0, 0]
        bits = Bits(self.data, self.pos)
        to_restart = self.restart
        next_restart = 0
        while True:
            buffer = [bytearray(width) if side == 1 else [0.0] * width for _ in range(rows_per)]
            for unit in range(across):
                if self.restart:
                    if to_restart == 0:
                        if bits.real - bits.at >= 8:
                            return self.fail("bad-data")
                        if bits.marker in (0, 0xD9):
                            return self.fail("truncated")
                        if bits.marker != 0xD0 + next_restart:
                            return self.fail("bad-data")
                        next_restart = (next_restart + 1) & 7
                        last = [0, 0, 0, 0]
                        bits = Bits(self.data, bits.after)
                        to_restart = self.restart
                    to_restart -= 1
                decoded = True
                for index, blocks_across, blocks_down, dc, ac in parts:
                    wanted = index == 0
                    for down in range(blocks_down):
                        for block_across in range(blocks_across):
                            size = bits.symbol(dc)
                            if size < 0 or size > 11:
                                decoded = False
                                break
                            last[index] = clamp(last[index] + bits.value(size), MOST_AVERAGE)
                            if wanted:
                                average = last[index] * (1 << successive) * steps[0]
                                coefficients = {0: clamp(average, MOST_COEFFICIENT)}
                            if ac is not None:
                                # Read the rest of the block. Each code and its
                                # bits come from one 40-bit window. If the
                                # coefficients are not wanted, the loop only
                                # skips the bits.
                                keep = wanted and side > 1
                                lookup = ac.lookup
                                coded = bits.data
                                at = bits.at
                                k = 1
                                while k < 64:
                                    offset = at & 7
                                    window = int.from_bytes(coded[at >> 3:(at >> 3) + 5], "big")
                                    entry = lookup[(window >> (24 - offset)) & 0xFFFF]
                                    if entry is None:
                                        decoded = False
                                        break
                                    length = entry >> 8
                                    run, size = (entry >> 4) & 15, entry & 15
                                    at += length
                                    if size == 0:
                                        if run != 15:
                                            break
                                        k += 16
                                        continue
                                    k += run
                                    if k > 63 or size > 10:
                                        decoded = False
                                        break
                                    if keep:
                                        number = (window >> (40 - offset - length - size)) & ((1 << size) - 1)
                                        if number < (1 << (size - 1)):
                                            number -= (1 << size) - 1
                                        coefficients[NATURAL[k]] = clamp(number * steps[k], MOST_COEFFICIENT)
                                    at += size
                                    k += 1
                                bits.at = at
                                if not decoded:
                                    break
                            if wanted:
                                place(buffer, coefficients, side, transform,
                                      (unit * blocks_across + block_across) * side, down * side)
                        if not decoded:
                            break
                    if not decoded:
                        break
                if bits.at > bits.real:
                    # The blocks ran past the coded data. The result is
                    # truncated if that data ended with the file or with the end
                    # marker.
                    return self.fail("truncated" if bits.marker in (0, 0xD9) else "bad-data")
                if not decoded:
                    return self.fail("bad-data")
            for row in buffer:
                if len(reading.rows) == out_height:
                    break
                reading.rows.append(bytes(row[:out_width]) if side == 1 else row[:out_width])
            if len(reading.rows) == out_height:
                return reading


    def every_scan(self) -> Reading:
        """Returns the rows of a progressive JPEG from its recorded scans. It
        decodes each scan over the whole image, in the file's order, and then
        turns every block into pixels.

        The JPEG reader reads the scans in step. It stops at the first row of
        units for which a scan's data is invalid or missing, and reports that
        scan's failure. In each row it checks the scans of averages first, in
        the file's order, and then the other scans, block by block. A scan's
        part of a block depends only on that scan's earlier data and on the
        block's coefficients from earlier scans. So a scan that this function
        decodes by itself fails at the place where it would fail in step, unless
        another scan fails first.
        """
        header = self.header
        reading = self.reading
        # A JPEG has rows only if a scan holds the first bits of Y's averages.
        if not any(scan.start == 0 and scan.high == 0 for scan in self.recorded):
            return self.fail("no-room" if self.averages_left_out else "truncated")
        side = 8 // reading.reduction
        gray = self.components[0]
        across = (header.width + 7) // 8  # Y's own blocks.
        down = (header.height + 7) // 8
        rows_per_unit = 1 if header.components == 1 else gray[2]  # Rows of Y's blocks in a row of units.
        units_across = across if header.components == 1 else (header.width + 8 * gray[1] - 1) // (8 * gray[1])
        unit_rows = (down + rows_per_unit - 1) // rows_per_unit
        memory = reading.room if self.rows_given is None else self.rows_given
        if across * side * rows_per_unit * side > memory:
            return self.fail("no-room")
        # Y's averages, extended to whole units, and its other coefficients in
        # the order in which the file codes them.
        averages = [[0] * (units_across * 4) for _ in range(unit_rows * rows_per_unit)]
        others = [[[0] * 64 for _ in range(across)] for _ in range(down)]
        failures = []  # Each has its place in the JPEG reader's order, and its status.

        def after(bits: Bits, decoded: bool) -> str | None:
            if bits.at > bits.real:
                return "truncated" if bits.marker in (0, 0xD9) else "bad-data"
            return None if decoded else "bad-data"

        def restarted(bits: Bits, expected: int) -> str | None:
            if bits.real - bits.at >= 8:
                return "bad-data"
            if bits.marker in (0, 0xD9):
                return "truncated"
            return None if bits.marker == 0xD0 + expected else "bad-data"

        for number, scan in enumerate(self.recorded):
            bits = Bits(self.data, scan.pos)
            to_restart = scan.restart
            next_restart = 0
            plus = 1 << scan.low
            if scan.start == 0:
                # Read averages: a row of units at a time if the scan holds
                # several components, and otherwise Y's own blocks.
                together = len(scan.chosen) > 1
                last = [0] * len(scan.chosen)
                rows = unit_rows if together else down
                for row in range(rows):
                    where = (row if together else row // rows_per_unit, 0, number, 0, 0)
                    for unit in range(units_across if together else across):
                        failed = None
                        if scan.restart:
                            if to_restart == 0:
                                failed = restarted(bits, next_restart)
                                next_restart = (next_restart + 1) & 7
                                last = [0] * len(scan.chosen)
                                bits = Bits(self.data, bits.after) if failed is None else bits
                                to_restart = scan.restart
                            to_restart -= 1
                        decoded = True
                        for at, index in enumerate(scan.chosen):
                            if failed is not None or not decoded:
                                break
                            wide = self.components[index][1] if together else 1
                            high = self.components[index][2] if together else 1
                            for y in range(high):
                                for x in range(wide):
                                    if not decoded:
                                        break
                                    line = averages[row * rows_per_unit + y] if together else averages[row]
                                    column = unit * wide + x
                                    if scan.high:
                                        if bits.number(1) and index == 0:
                                            line[column] |= plus
                                        continue
                                    size = bits.symbol(scan.tables[at])
                                    if size < 0 or size > 11:
                                        decoded = False
                                        break
                                    last[at] = clamp(last[at] + bits.value(size), MOST_AVERAGE)
                                    if index == 0:
                                        line[column] = clamp(last[at] * plus, MOST_AVERAGE)
                        failed = failed or after(bits, decoded)
                        if failed is not None:
                            failures.append((where, failed))
                            break
                    else:
                        continue
                    break
                continue
            # Read other coefficients: Y's own blocks, row by row.
            table = scan.tables[0]
            run_of_blocks = 0
            failed = None
            for y in range(down):
                for x in range(across):
                    block = others[y][x]
                    if scan.restart:
                        if to_restart == 0:
                            failed = restarted(bits, next_restart)
                            if failed is not None:
                                break
                            next_restart = (next_restart + 1) & 7
                            bits = Bits(self.data, bits.after)
                            run_of_blocks = 0
                            to_restart = scan.restart
                        to_restart -= 1
                    decoded = True
                    k = scan.start
                    if scan.high == 0 and run_of_blocks > 0:
                        run_of_blocks -= 1
                        continue
                    if scan.high == 0:
                        while k <= scan.end:
                            symbol = bits.symbol(table)
                            if symbol < 0:
                                decoded = False
                                break
                            run, size = symbol >> 4, symbol & 15
                            if size == 0:
                                if run == 15:
                                    k += 16
                                    continue
                                run_of_blocks = (1 << run) - 1 + bits.number(run)
                                break
                            k += run
                            if k > scan.end or size > 10:
                                decoded = False
                                break
                            block[k] = bits.value(size) * plus
                            k += 1
                    else:
                        # Read one more bit of each coefficient that has a
                        # value, and between them, the first bit of some that
                        # have none (T.81 G.1.2.3).
                        while run_of_blocks == 0 and k <= scan.end:
                            symbol = bits.symbol(table)
                            if symbol < 0:
                                decoded = False
                                break
                            run, size = symbol >> 4, symbol & 15
                            fresh = 0
                            if size:
                                if size != 1:
                                    decoded = False
                                    break
                                fresh = plus if bits.number(1) else -plus
                            elif run != 15:
                                run_of_blocks = (1 << run) + bits.number(run)
                                break
                            while k <= scan.end:
                                if block[k]:
                                    if bits.number(1) and not block[k] & plus:
                                        block[k] += plus if block[k] > 0 else -plus
                                elif run == 0:
                                    break
                                else:
                                    run -= 1
                                k += 1
                            if fresh:
                                if k > scan.end:
                                    decoded = False
                                    break
                                block[k] = fresh
                            k += 1
                        if decoded and run_of_blocks > 0:
                            while k <= scan.end:
                                if block[k] and bits.number(1) and not block[k] & plus:
                                    block[k] += plus if block[k] > 0 else -plus
                                k += 1
                            run_of_blocks -= 1
                    failed = after(bits, decoded)
                    if failed is not None:
                        break
                if failed is not None:
                    failures.append(((y // rows_per_unit, 1, y, x, number), failed))
                    break

        good_rows = unit_rows
        if failures:
            where, status = min(failures)
            good_rows = where[0]
            reading.status = status
        out_width, out_height = header.size_at(self.asked, True)
        steps = self.gray_steps
        transform = TRANSFORMS.get(side)
        for unit_row in range(good_rows):
            buffer = [bytearray(across * side) if side == 1 else [0.0] * (across * side)
                      for _ in range(rows_per_unit * side)]
            for inner in range(rows_per_unit):
                y = unit_row * rows_per_unit + inner
                if y >= down:
                    break
                for x in range(across):
                    coefficients = {0: clamp(averages[y][x] * steps[0], MOST_COEFFICIENT)}
                    if side > 1:
                        block = others[y][x]
                        for k in range(1, 64):
                            if block[k]:
                                coefficients[NATURAL[k]] = clamp(block[k] * steps[k], MOST_COEFFICIENT)
                    place(buffer, coefficients, side, transform, x * side, inner * side)
            for row in buffer:
                if len(reading.rows) == out_height:
                    break
                reading.rows.append(bytes(row[:out_width]) if side == 1 else row[:out_width])
        return reading


def place(buffer: list, coefficients: dict[int, int], side: int, transform: list[list[float]] | None, left: int,
          top: int) -> None:
    """Writes a block's pixels at their position in a row of blocks. At an
    eighth, the pixel is the block's average as the JPEG reader computes it. At
    larger sizes, the pixels are in floating point, before rounding."""
    if side == 1:
        buffer[top][left] = min(255, max(0, ((coefficients[0] + 4) >> 3) + 128))
        return
    # Transform across each row of frequencies, and then down.
    rows: dict[int, list[float]] = {}
    for at, value in coefficients.items():
        partial = rows.get(at >> 3)
        if partial is None:
            partial = rows[at >> 3] = [0.0] * side
        across = transform[at & 7]
        for x in range(side):
            partial[x] += across[x] * value
    for y in range(side):
        row = buffer[top + y]
        for x in range(side):
            total = 128.0
            for v, partial in rows.items():
                total += transform[v][y] * partial[x]
            row[left + x] = min(255.0, max(0.0, total))


def read_jpeg(data: bytes, reduction: int = 1, *, rows_wanted: bool = True, rows_given: int | None = None,
              scans: str = "all", scan_room: int | None = None) -> Reading:
    """Returns what the JPEG reader should return for `data` read at a
    reduction, by the rules that its header states.

    `rows_given` is the memory for rows, or None for what the JPEG needs.
    `scans` is "all" to read a progressive JPEG by every scan that holds Y, as
    bn-jpeg does by default, or "first" to read it by its first scan alone, at
    an eighth. `scan_room` is the memory for scans, or None for ample memory.
    With 0, the JPEG reader cannot read a progressive JPEG by every scan.
    """
    return _Reader(data, reduction, rows_wanted, rows_given, scans, scan_room).read()
