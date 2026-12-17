"""A second JPEG decoder, which shares none of the code of the firmware's (draw/jpeg.h).

It parses the whole file at once by the rules that draw/jpeg.h states,
decodes the coded data one symbol at a time, and turns Y's blocks back into
pixels. At an eighth of its size, a picture is each block's average, computed
in integers as the firmware's decoder computes it, and the two must agree byte
for byte. At larger sizes, it turns each block into pixels in floating point
by T.81's inverse transform (at a half or a quarter, each pixel is the average
of the pixels it represents), and every pixel that the firmware's decoder
returns must be within a gray level of it.
"""

from __future__ import annotations

import math
import struct
import zlib
from dataclasses import dataclass, field

# Where each coefficient goes in its block, in the order they are coded.
NATURAL = (0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7,
           14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46,
           53, 60, 61, 54, 47, 55, 62, 63)
# The frame headers: every marker from 0xC0 to 0xCF but the Huffman tables,
# JPG and the arithmetic conditioning.
FRAMES = frozenset(range(0xC0, 0xD0)) - {0xC4, 0xC8, 0xCC}
PROGRESSIVE_FRAMES = frozenset((0xC2, 0xC6, 0xCA, 0xCE))
READ_FRAMES = frozenset((0xC0, 0xC1, 0xC2))
# Limits that draw/jpeg.h states: the fill bytes allowed before a marker in
# coded data, the bounds the JPEG reader clamps a dequantized coefficient
# and an average to, and how much it reads from its source at a time.
MOST_FILL = 16
MOST_COEFFICIENT = 16383
MOST_AVERAGE = 32767
INPUT_BYTES = 512
# The most memory bn-jpeg provides the JPEG reader for rows: a picture that
# needs more fails with no-room.
MOST_ROOM = 268435456
KINDS = {(1, 1): "4:4:4", (2, 1): "4:2:2", (2, 2): "4:2:0", (1, 2): "4:4:0", (4, 1): "4:1:1"}


def clamp(value: int, most: int) -> int:
    return -most if value < -most else most if value > most else value


@dataclass
class Reading:
    status: str = "ok"
    header: tuple[int, int, str] | None = None  # Width, height, kind.
    reduction: int = 1  # The reduction actually used.
    # The rows decoded: bytes at an eighth, and at any other reduction lists
    # of floating-point numbers, each pixel before it is rounded.
    rows: list = field(default_factory=list)
    room: int = 0
    passed: int = 0
    scans: int = 0
    junk: int = 0
    header_bytes: int = 0  # How far into the file the header ends.
    frame: Header | None = None  # The whole frame header, once it is read.

    def crc(self) -> int:
        crc = 0
        for row in self.rows:
            crc = zlib.crc32(row, crc)
        return crc

    def line(self, *, with_crc: bool = True) -> str:
        """The line `bn-jpeg read` prints for this reading; with dashes for the checksum if it is not known."""
        crc = f"{self.crc():08x}" if with_crc or not self.rows else "--------"
        if self.header is None:
            return f"{self.status} {crc} - - - - 0 0 {self.passed} {self.scans} {self.junk}"
        width, height, kind = self.header
        return (f"{self.status} {crc} {width} {height} {kind} {self.reduction} {len(self.rows)} {self.room} "
                f"{self.passed} {self.scans} {self.junk}")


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

    def taken(self, asked: int) -> int:
        return 8 if self.progressive else asked

    def size_at(self, asked: int) -> tuple[int, int]:
        by = self.taken(asked)
        return (self.width + by - 1) // by, (self.height + by - 1) // by

    def room(self, asked: int) -> int:
        across, down = self.gray
        if self.width == 0 or self.height == 0 or across == 0 or down == 0:
            return 0
        side = 8 // self.taken(asked)
        if self.components == 1:
            return (self.width + 7) // 8 * side * side
        if self.components != 3 or self.colour[0] > across or self.colour[1] > down:
            return 0
        units = (self.width + 8 * across - 1) // (8 * across)
        return units * across * side * down * side


def reduction_for(header: Header, width: int, height: int) -> int:
    """The reduction at which the firmware decodes a picture to show it at a given size."""
    if header.progressive:
        return 8
    for reduction in (8, 4, 2):
        across, down = header.size_at(reduction)
        if across >= width and down >= height:
            return reduction
    return 1


class Table:
    """A table of Huffman codes: for each value the next 16 bits may have, the code they begin with as
    (length << 8) | value, or None."""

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
            # None of the codes may be all ones.
            if counts[length - 1] and code >= (1 << length):
                self.sound = False
                return
            code <<= 1


def _data_run(data: bytes, pos: int) -> tuple[bytes, int, int]:
    """A scan's coded data from `pos`. Returns its bytes with the 0 after each 0xFF removed; the marker that ends it,
    0 for the end of the file, or 0xFF for more fill bytes than are allowed; and the position after the marker."""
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
    """The bits of one stretch of coded data, which reads as 0 bits past its end."""

    __slots__ = ("data", "at", "real", "marker", "after")

    def __init__(self, data: bytes, pos: int):
        run, self.marker, self.after = _data_run(data, pos)
        self.real = len(run) * 8
        # Enough 0 bytes past the end for a whole unit of blocks coded with the longest codes.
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
        """Reads `count` bits as a number, as T.81 F.2.2.1 decodes them."""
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


def _transform_table(side: int) -> list[list[float]]:
    """[u][X]: what frequency u contributes to pixel X of a block `side` pixels across, averaged over the pixels X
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
    """The second reading of one file."""

    def __init__(self, data: bytes, reduction: int, rows_wanted: bool, rows_given: int | None):
        self.data = data
        self.asked = reduction
        self.rows_wanted = rows_wanted
        self.rows_given = rows_given  # Memory for rows, if not what the picture needs.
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
                return self.fail("truncated" if self.frame_seen else "bad-header")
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
        """Handles a marker and what follows it. Returns the reading if that ends it, and None otherwise."""
        while True:
            if marker == 0xD8:
                return self.fail("bad-marker")
            if marker == 0xD9:
                return self.fail("truncated" if self.frame_seen else "bad-header")
            if marker == 0x01 or 0xD0 <= marker <= 0xD7:
                self.reading.passed += 1
                return None
            length = self.take(2)
            if length is None:
                return self.fail("truncated")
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
        reading.reduction = header.taken(self.asked)
        reading.room = header.room(self.asked)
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

    def pass_scan(self) -> Reading | int:
        data = self.data
        saw_ff = False
        while True:
            if self.pos >= len(data):
                return self.fail("truncated")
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
        # in a unit, its tables, and its steps of quantization.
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
                                # The rest of the block: each code and its bits come from one 40-bit window.
                                # Where the coefficients are not wanted, the loop only skips the bits.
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
                    # Past the coded data: truncated if it ran into the end of the file or of the picture.
                    return self.fail("truncated" if bits.marker in (0, 0xD9) else "bad-data")
                if not decoded:
                    return self.fail("bad-data")
            for row in buffer:
                if len(reading.rows) == out_height:
                    break
                reading.rows.append(bytes(row[:out_width]) if side == 1 else row[:out_width])
            if len(reading.rows) == out_height:
                return reading


def place(buffer: list, coefficients: dict[int, int], side: int, transform: list[list[float]] | None, left: int,
          top: int) -> None:
    """Writes a block's pixels at their position in a row of blocks: at an eighth, its average as the JPEG reader
    computes it, and otherwise in floating point, before rounding."""
    if side == 1:
        buffer[top][left] = min(255, max(0, ((coefficients[0] + 4) >> 3) + 128))
        return
    # Across each row of frequencies, then down.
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


def read_jpeg(data: bytes, reduction: int = 1, *, rows_wanted: bool = True, rows_given: int | None = None) -> Reading:
    """What the JPEG reader should return for `data` read at a reduction, by the rules its header states.
    `rows_given` is the memory for rows, if not what the picture needs."""
    return _Reader(data, reduction, rows_wanted, rows_given).read()
