#!/usr/bin/env python3
"""End-to-end check of bn-jpeg, and through it of the JPEG reader, run by CTest.

The test compares bn-jpeg with a second reading of the same pictures, by a
decoder that shares none of its code (reference/jpeg.py). At an eighth of
a picture's size, the two must agree byte for byte. At larger sizes, the
second reading computes each pixel in floating point, and every pixel that
bn-jpeg returns must be within a gray level of it.

An encoder written here generates pictures at random: baseline and
extended (some with 16-bit quantization tables), progressive, gray, and
YCbCr with every sampling that books use, sides that are not whole
blocks, restart markers, the standard Huffman tables and tables made for
the picture, a baseline picture in several scans (sometimes with a color
component's scan first), segments to skip, bytes between segments that
are not markers, and fill bytes before markers. A progressive picture has
its coefficients divided among scans by frequency and by bit, with scans
that refine the averages and the other coefficients, and some count the
blocks that have no further coefficient in runs. For each picture:

  - `bn-jpeg read --reduce 8` must print what the second reading reports:
    the status, the checksum of the gray, the header, the reduction, the
    rows, the memory they need, and the segments, scans and bytes skipped;
    and for a progressive picture, which bn-jpeg reads by every scan that
    holds Y, how many scans it decoded and left out. It must print the same
    when given the file in pieces of one byte or of seven;
  - read at full size, a half or a quarter, it must print the same except
    for the checksum, and the rows it writes with --out must be within a
    gray level of the second reading's and match the checksum it prints;
  - a progressive picture read with `--scans first` must be what the second
    reading reports for its first scan alone, at an eighth;
  - `bn-jpeg header` must read the header, and no more of the file past it
    than fills the JPEG reader's buffer of 512 bytes.

Then the test checks pictures of the kinds the JPEG reader does not
support, which bn-jpeg must reject after reading their header. It also
damages the same pictures: it truncates one anywhere, changes a byte,
makes a restart marker wrong or removes it, or removes a table that a scan
needs. bn-jpeg must end with the same status as the second reading, with
the same rows before the fault. A progressive picture with more scans of Y
than the JPEG reader decodes must come out as the scans it decodes leave
it, and one read with no memory for scans must be rejected.

It then has `bn-jpeg book` read a ZIP file of pictures laid out like an
EPUB. And it scales some of the good pictures up, down, or both at once
through the firmware's scaler (`--width`, `--height`), at the reduction at
which the firmware would decode them, and compares them with a simple
scaling of the second reading's rows.

The script tools/check-books.py also compares bn-jpeg with the second
reading (read_jpeg) on real books, at an eighth.

usage: jpeg_tool.py BN_JPEG WORK_DIR
"""

from __future__ import annotations

import math
import random
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from reference.jpeg import INPUT_BYTES, MOST_SCANS, NATURAL, Reading, read_jpeg, reduction_for  # noqa: E402
from support import Failure, expect  # noqa: E402
# ---- Making pictures ----

# The tables of T.81 Annex K: quantization for Y and for color, in their
# natural order, and the Huffman codes for each.
STANDARD_STEPS = (
    (16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29,
     51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121,
     120, 101, 72, 92, 95, 98, 112, 100, 103, 99),
    (17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99,
     99, 99, 99, 99) + (99,) * 32,
)
STANDARD_CODES = {
    (0, 0): (bytes((0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0)), bytes(range(12))),
    (0, 1): (bytes((0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0)), bytes(range(12))),
    (1, 0): (bytes((0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D)), bytes.fromhex(
        "01020300041105122131410613516107227114328191a1082342b1c11552d1f02433627282090a161718191a25262728292a3435363738"
        "393a434445464748494a535455565758595a636465666768696a737475767778797a838485868788898a92939495969798999aa2a3a4a5"
        "a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae1e2e3e4e5e6e7e8e9eaf1f2f3f4f5f6f7f8f9fa")),
    (1, 1): (bytes((0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77)), bytes.fromhex(
        "000102031104052131061241510761711322328108144291a1b1c109233352f0156272d10a162434e125f11718191a262728292a3536"
        "3738393a434445464748494a535455565758595a636465666768696a737475767778797a82838485868788898a92939495969798999aa2"
        "a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae2e3e4e5e6e7e8e9eaf2f3f4f5f6f7f8f9fa")),
}

# The forward transform's table, in whole numbers: FORWARD_ONE stands for 1. The encoder then computes in whole
# numbers only, so it writes the same file with every version of Python and on every system. In floating point it
# does not: a coefficient halfway between two steps goes either way with the last bit of a sum or a cosine.
FORWARD_ONE = 1 << 40
FORWARD = [[round((math.sqrt(0.5) if u == 0 else 1.0) / 2 * math.cos((2 * x + 1) * u * math.pi / 16) * FORWARD_ONE)
            for x in range(8)] for u in range(8)]


def segment(marker: int, body: bytes) -> bytes:
    return bytes((0xFF, marker)) + struct.pack(">H", len(body) + 2) + body


def magnitude(value: int) -> tuple[int, int]:
    """How many bits a number takes, and the bits, as T.81 codes it."""
    size = abs(value).bit_length()
    return size, (value if value >= 0 else value + (1 << size) - 1)


def made_codes(counts: dict[int, int]) -> tuple[bytes, bytes]:
    """A table of codes for the counted symbols, made as T.81 K.2 specifies: no code longer than 16 bits or all ones."""
    frequency = [0] * 257
    for symbol, number in counts.items():
        frequency[symbol] = number
    frequency[256] = 1  # So that no code is all ones.
    size = [0] * 257
    others = [-1] * 257
    while True:
        first = second = -1
        least = 1 << 62
        for i in range(257):
            if frequency[i] and frequency[i] <= least:
                least, first = frequency[i], i
        least = 1 << 62
        for i in range(257):
            if frequency[i] and frequency[i] <= least and i != first:
                least, second = frequency[i], i
        if second < 0:
            break
        frequency[first] += frequency[second]
        frequency[second] = 0
        size[first] += 1
        while others[first] >= 0:
            first = others[first]
            size[first] += 1
        others[first] = second
        size[second] += 1
        while others[second] >= 0:
            second = others[second]
            size[second] += 1
    bits = [0] * 33
    for i in range(257):
        if size[i]:
            bits[size[i]] += 1
    for i in range(32, 16, -1):
        while bits[i] > 0:
            j = i - 2
            while bits[j] == 0:
                j -= 1
            bits[i] -= 2
            bits[i - 1] += 1
            bits[j + 1] += 2
            bits[j] -= 1
    i = 16
    while bits[i] == 0:
        i -= 1
    bits[i] -= 1
    values = [symbol for length in range(1, 33) for symbol in range(256) if size[symbol] == length]
    return bytes(bits[1:17]), bytes(values)


def code_book(counts: bytes, values: bytes) -> dict[int, tuple[int, int]]:
    book = {}
    code = 0
    at = 0
    for length in range(1, 17):
        for _ in range(counts[length - 1]):
            book[values[at]] = (code, length)
            code += 1
            at += 1
        code <<= 1
    return book


class Writer:
    """Writes bits of coded data, with a 0 after each 0xFF."""

    def __init__(self):
        self.out = bytearray()
        self.bits = 0
        self.count = 0

    def put(self, value: int, count: int) -> None:
        self.bits = (self.bits << count) | (value & ((1 << count) - 1))
        self.count += count
        while self.count >= 8:
            self.count -= 8
            byte = (self.bits >> self.count) & 0xFF
            self.out.append(byte)
            if byte == 0xFF:
                self.out.append(0)
        self.bits &= (1 << self.count) - 1

    def pad(self) -> None:
        if self.count:
            self.put((1 << (8 - self.count)) - 1, 8 - self.count)


@dataclass
class Plan:
    """A picture to generate: its planes and how to code them."""
    width: int
    height: int
    marker: int  # The frame marker: 0xC0, 0xC1 or 0xC2.
    components: list[tuple[int, int, int, int]]  # Id, across, down, quantization table.
    planes: list[list[bytes]]
    steps: dict[int, tuple[int, ...]]  # In their natural order.
    wide_steps: bool = False  # Quantization tables of 16 bits.
    made_tables: bool = False
    restart: int = 0
    # The scans, each with its components (indices) and Ss, Se, Ah, Al.
    scans: list[tuple[list[int], int, int, int, int]] = field(default_factory=list)
    fill_before_restarts: int = 0
    end: bool = True
    # Whether a progressive scan counts the blocks that have no further coefficient in runs, which takes tables made
    # for the picture: the standard's have no codes for runs.
    block_runs: bool = False
    # Damage: each run of blocks that a restart marker ends counts one block more than the blocks before the marker.
    run_past_restart: bool = False


def block_of(plan: Plan, cache: list[dict], index: int, bx: int, by: int) -> list[int]:
    """A block of a component, quantized, in the order its coefficients are coded. Computed when first needed, with
    the plane's last row and column repeated past its edges."""
    if (bx, by) in cache[index]:
        return cache[index][(bx, by)]
    plane = plan.planes[index]
    height, width = len(plane), len(plane[0])
    pixels = [[plane[min(height - 1, by * 8 + y)][min(width - 1, bx * 8 + x)] - 128 for x in range(8)]
              for y in range(8)]
    if all(value == pixels[0][0] for row in pixels for value in row):
        # A single gray: only its average, which is what the transform would produce.
        natural = [8 * pixels[0][0] * FORWARD_ONE * FORWARD_ONE] + [0] * 63
    else:
        # Across each row, then down each column.
        rows = [[sum(FORWARD[u][x] * row[x] for x in range(8)) for u in range(8)] for row in pixels]
        natural = [sum(FORWARD[v][y] * rows[y][u] for y in range(8)) for v in range(8) for u in range(8)]
    steps = plan.steps[plan.components[index][3]]
    out = []
    for k in range(64):
        # Rounded to the nearest step, and from halfway between two, away from zero.
        value, step = natural[NATURAL[k]], steps[NATURAL[k]] * FORWARD_ONE * FORWARD_ONE
        out.append((2 * abs(value) + step) // (2 * step) * (1 if value >= 0 else -1))
    cache[index][(bx, by)] = out
    return out


def scan_units(plan: Plan, scan: tuple) -> list[list[tuple[int, int]]]:
    """The units of a scan, each a list of its blocks as (component, block across, block down) in coding order."""
    chosen = scan[0]
    most_across = max(component[1] for component in plan.components)
    most_down = max(component[2] for component in plan.components)
    if len(chosen) == 1:
        index = chosen[0]
        _, across, down, _ = plan.components[index]
        width = (plan.width * across + most_across - 1) // most_across
        height = (plan.height * down + most_down - 1) // most_down
        return [[(index, bx, by)] for by in range((height + 7) // 8) for bx in range((width + 7) // 8)]
    units = []
    for my in range((plan.height + 8 * most_down - 1) // (8 * most_down)):
        for mx in range((plan.width + 8 * most_across - 1) // (8 * most_across)):
            unit = []
            for index in chosen:
                _, across, down, _ = plan.components[index]
                unit += [(index, mx * across + h, my * down + v) for v in range(down) for h in range(across)]
            units.append(unit)
    return units


def scan_symbols(plan: Plan, cache: list[dict], scan: tuple, tables: dict[int, tuple[int, int]]) -> list[list[tuple]]:
    """What a scan codes, unit by unit: (table, symbol, bits, count), with the table None for bits written alone.
    `tables` gives each component its (DC, AC) table numbers."""
    chosen, start, end, high, low = scan
    units = []
    last = {index: 0 for index in chosen}
    restart = plan.restart
    runs = plan.block_runs and plan.made_tables
    # A run of blocks that have no further coefficient in the scan, and the bits that refine their coefficients,
    # which follow the run's code (T.81 G.1.2.2 and G.1.2.3).
    run_of_blocks = 0
    held: list[int] = []
    rest_table = (1, tables[chosen[0]][1])

    def put_run(into: list) -> None:
        nonlocal run_of_blocks
        if run_of_blocks:
            size = run_of_blocks.bit_length() - 1
            into.append((rest_table, size << 4, run_of_blocks & ((1 << size) - 1), size))
            run_of_blocks = 0
        into.extend((None, 0, bit, 1) for bit in held)
        held.clear()

    for number, unit in enumerate(scan_units(plan, scan)):
        if restart and number % restart == 0:
            last = {index: 0 for index in chosen}
            if number:
                run_of_blocks += plan.run_past_restart and run_of_blocks > 0
                put_run(units[-1])
        coded = []
        for index, bx, by in unit:
            block = block_of(plan, cache, index, bx, by)
            dc_table, ac_table = tables[index]
            if start == 0 and high == 0:
                average = block[0] >> low
                size, bits = magnitude(average - last[index])
                last[index] = average
                coded.append(((0, dc_table), size, bits, size))
                if plan.marker == 0xC2:
                    continue
                run = 0
                for k in range(1, 64):
                    if block[k] == 0:
                        run += 1
                        continue
                    while run > 15:
                        coded.append(((1, ac_table), 0xF0, 0, 0))
                        run -= 16
                    size, bits = magnitude(block[k])
                    coded.append(((1, ac_table), (run << 4) | size, bits, size))
                    run = 0
                if run:
                    coded.append(((1, ac_table), 0x00, 0, 0))
            elif start == 0:
                coded.append((None, 0, (block[0] >> low) & 1, 1))
            elif high == 0:
                # The first bits of each coefficient: its size without its low bits.
                run = 0
                for k in range(start, end + 1):
                    value = int(block[k] / (1 << low))
                    if value == 0:
                        run += 1
                        continue
                    put_run(coded)
                    while run > 15:
                        coded.append(((1, ac_table), 0xF0, 0, 0))
                        run -= 16
                    size, bits = magnitude(value)
                    coded.append(((1, ac_table), (run << 4) | size, bits, size))
                    run = 0
                if run:
                    run_of_blocks += 1
                    if not runs or run_of_blocks == 0x7FFF:
                        put_run(coded)
            else:
                # One more bit: a coefficient whose size is 1 at this bit gets its value here, and one that already
                # has a value gets a bit, which follows the next code.
                sizes = [abs(block[k]) >> low for k in range(64)]
                last_new = max((k for k in range(start, end + 1) if sizes[k] == 1), default=0)
                run = 0
                corrections: list[int] = []
                for k in range(start, end + 1):
                    if sizes[k] == 0:
                        run += 1
                        continue
                    # Sixteen coefficients without a value are passed over together only before one that gets a value.
                    while run > 15 and k <= last_new:
                        put_run(coded)
                        coded.append(((1, ac_table), 0xF0, 0, 0))
                        run -= 16
                        coded.extend((None, 0, bit, 1) for bit in corrections)
                        corrections = []
                    if sizes[k] > 1:
                        corrections.append(sizes[k] & 1)
                        continue
                    put_run(coded)
                    coded.append(((1, ac_table), (run << 4) | 1, 1 if block[k] > 0 else 0, 1))
                    coded.extend((None, 0, bit, 1) for bit in corrections)
                    corrections = []
                    run = 0
                if run or corrections:
                    run_of_blocks += 1
                    held.extend(corrections)
                    if not runs or run_of_blocks == 0x7FFF:
                        put_run(coded)
        units.append(coded)
    if units:
        put_run(units[-1])
    return units


def encode(plan: Plan, rng: random.Random, *, extras: bool = True) -> bytes:
    """Encodes a plan as a file, with the optional segments and bytes that may surround its markers if `extras`."""
    cache: list[dict] = [{} for _ in plan.components]
    # Y's tables are 0 and the color's 1, or occasionally the other way around.
    swapped = rng.random() < 0.2
    tables = {index: ((1, 1) if (index > 0) != swapped else (0, 0)) for index in range(len(plan.components))}
    if plan.marker != 0xC0 and rng.random() < 0.3:
        tables = {index: (2 + index % 2, 3 - index % 2) for index in range(len(plan.components))}
    scans = [(scan, scan_symbols(plan, cache, scan, tables)) for scan in plan.scans]

    out = bytearray(b"\xff\xd8")

    def between() -> None:
        """Writes what may come before a marker: bytes that are not a marker, and fill bytes."""
        if extras and rng.random() < 0.1:
            out.extend(bytes(rng.choice((0, 1, 0x7F, 0xFE)) for _ in range(rng.randint(1, 4))))
        if extras and rng.random() < 0.05:
            out.extend(b"\xff\x00")
        if extras and rng.random() < 0.1:
            out.extend(b"\xff" * rng.randint(1, 20))

    def add(marker: int, body: bytes) -> None:
        between()
        out.extend(segment(marker, body))

    if extras and rng.random() < 0.6:
        add(0xE0, b"JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00")
    if extras and rng.random() < 0.2:
        add(0xE1, b"Exif\x00\x00" + rng.randbytes(rng.randint(0, 40)))
    if extras and rng.random() < 0.1 and len(plan.components) == 3:
        add(0xEE, b"Adobe\x00\x64\x00\x00\x00\x00\x01")
    if extras and rng.random() < 0.1:
        add(0xFE, b"made up for a test")
    if extras and rng.random() < 0.05:
        between()
        out.extend(b"\xff\x01")
    precision = 1 if plan.wide_steps else 0
    body = bytearray()
    for number, steps in sorted(plan.steps.items()):
        body.append(precision << 4 | number)
        zigzag = [steps[NATURAL[k]] for k in range(64)]
        body += bytes(zigzag) if precision == 0 else struct.pack(">64H", *zigzag)
    add(0xDB, bytes(body))
    frame = bytearray(struct.pack(">BHHB", 8, plan.height, plan.width, len(plan.components)))
    for identity, across, down, table in plan.components:
        frame += bytes((identity, across << 4 | down, table))
    add(plan.marker, bytes(frame))
    if extras and rng.random() < 0.1:
        add(0xEE, b"Adobe\x00\x64\x00\x00\x00\x00\x00")  # After the frame, where the JPEG reader ignores it.
    if plan.restart or (extras and rng.random() < 0.05):
        add(0xDD, struct.pack(">H", plan.restart))
    defined: dict[tuple[int, int], tuple[bytes, bytes]] = {}
    for scan, units in scans:
        wanted: dict[tuple[int, int], dict[int, int]] = {}
        for unit in units:
            for table, symbol, _, _ in unit:
                if table is not None:
                    wanted.setdefault(table, {})
                    wanted[table][symbol] = wanted[table].get(symbol, 0) + 1
        body = bytearray()
        for table, counts in sorted(wanted.items()):
            if plan.made_tables:
                codes = made_codes(counts)
            else:
                codes = STANDARD_CODES[(table[0], table[1] % 2)]
            if defined.get(table) != codes:
                body += bytes((table[0] << 4 | table[1],)) + codes[0] + codes[1]
                defined[table] = codes
        if body:
            add(0xC4, bytes(body))
        chosen, start, end, high, low = scan
        header = bytearray((len(chosen),))
        for index in chosen:
            dc_table, ac_table = tables[index]
            header += bytes((plan.components[index][0], dc_table << 4 | ac_table))
        header += bytes((start, end, high << 4 | low))
        add(0xDA, bytes(header))
        books = {table: code_book(*codes) for table, codes in defined.items()}
        writer = Writer()
        for number, unit in enumerate(units):
            if plan.restart and number and number % plan.restart == 0:
                writer.pad()
                writer.out += b"\xff" * (1 + plan.fill_before_restarts) + bytes((0xD0 + (number // plan.restart - 1) % 8,))
            for table, symbol, bits, count in unit:
                if table is not None:
                    code, length = books[table][symbol]
                    writer.put(code, length)
                writer.put(bits, count)
        writer.pad()
        out += writer.out
    if plan.end:
        between()
        out += b"\xff\xd9"
    return bytes(out)


def made_plane(rng: random.Random, width: int, height: int) -> list[bytes]:
    """Pixels of one kind or another: smooth, noisy, hard-edged, or one gray."""
    kind = rng.randrange(5)
    if kind == 0:
        dx, dy, base = rng.uniform(-6, 6), rng.uniform(-6, 6), rng.randint(0, 255)
        return [bytes(min(255, max(0, int(base + dx * x + dy * y + rng.randint(-3, 3)))) for x in range(width))
                for y in range(height)]
    if kind == 1:
        return [rng.randbytes(width) for _ in range(height)]
    if kind == 2:
        size = rng.choice((1, 3, 5, 8))
        return [bytes(255 if ((x // size) + (y // size)) % 2 else 0 for x in range(width)) for y in range(height)]
    if kind == 3:
        value = rng.randint(0, 255)
        return [bytes([value]) * width for _ in range(height)]
    return [bytes(int(127.5 + 127.5 * math.sin(x / rng.uniform(1, 9)) * math.cos(y / 4)) for x in range(width))
            for y in range(height)]


def made_steps(rng: random.Random, which: int, wide: bool) -> tuple[int, ...]:
    quality = rng.choice((5, 25, 50, 75, 90, 100, rng.randint(1, 100)))
    scale = 5000 // quality if quality < 50 else 200 - 2 * quality
    most = 2000 if wide else 255
    steps = [min(most, max(1, (base * scale + 50) // 100)) for base in STANDARD_STEPS[which]]
    if wide and rng.random() < 0.5:
        steps = [min(most, step * rng.randint(1, 8)) for step in steps]
    return tuple(steps)


def made_plan(rng: random.Random) -> Plan:
    """A picture of a kind chosen at random."""
    marker = rng.choice((0xC0, 0xC0, 0xC1, 0xC2, 0xC2))
    gray = rng.random() < 0.3
    across, down = rng.choice(((1, 1), (2, 1), (2, 2), (1, 2), (4, 1))) if not gray else rng.choice(((1, 1), (2, 2)))
    width = rng.choice((1, 7, 8, 9, 16, 17, rng.randint(1, 72)))
    height = rng.choice((1, 8, 15, rng.randint(1, 40)))
    if gray:
        components = [(1, across, down, 0)]
    else:
        ids = (1, 2, 3) if rng.random() < 0.8 else (0, 1, 2)
        components = [(ids[0], across, down, 0), (ids[1], 1, 1, 1), (ids[2], 1, 1, 1)]
    planes = []
    for _, h, v, _ in components:
        planes.append(made_plane(rng, (width * h + across - 1) // across, (height * v + down - 1) // down))
    wide = marker != 0xC0 and rng.random() < 0.4
    steps = {0: made_steps(rng, 0, wide)}
    if not gray:
        steps[1] = made_steps(rng, 1, wide)
    plan = Plan(width, height, marker, components, planes, steps, wide_steps=wide, made_tables=rng.random() < 0.5,
                restart=rng.choice((0, 0, 0, 1, 2, 3, 5)), end=rng.random() < 0.9)
    plan.fill_before_restarts = rng.choice((0, 0, 0, 0, 1, 16))
    every = list(range(len(components)))
    if marker == 0xC2:
        low = rng.choice((0, 1))
        if gray or rng.random() < 0.5:
            plan.scans = [([0], 0, 0, 0, low)] + [([index], 0, 0, 0, low) for index in every[1:]]
            if not gray and rng.random() < 0.3:
                plan.scans = [plan.scans[1], plan.scans[0]] + plan.scans[2:]
        else:
            plan.scans = [(every, 0, 0, 0, low)]
        # The other coefficients, Y's in two ranges of frequency, without their lowest bits; then a scan for each
        # of those bits, and one for the averages' lowest bit.
        rest_low = rng.choice((0, 0, 1, 2, 3))
        colour_low = rng.choice((0, 0, 1))
        plan.block_runs = rng.random() < 0.7
        split = rng.choice((1, 5, 5, 20, 62))
        plan.scans += [([0], 1, split, 0, rest_low)] + [([index], 1, 63, 0, colour_low) for index in every[1:]]
        plan.scans += [([0], split + 1, 63, 0, rest_low)]
        later = [([0], 1, 63, bit, bit - 1) for bit in range(rest_low, 0, -1)]
        if colour_low:
            later += [([index], 1, 63, 1, 0) for index in every[1:]]
        if low:
            later.insert(rng.randint(0, len(later)), (every, 0, 0, 1, 0))
        plan.scans += later
    elif gray or rng.random() < 0.7:
        plan.scans = [(every, 0, 63, 0, 0)]
    else:
        order = every[:]
        rng.shuffle(order)
        plan.scans = [([index], 0, 63, 0, 0) for index in order]
    return plan


def made_up(rng: random.Random) -> bytes:
    return encode(made_plan(rng), rng)


def refused(rng: random.Random) -> list[tuple[str, bytes]]:
    """Pictures of the kinds the JPEG reader does not support, each made by changing the header of one it supports."""
    plan = made_plan(random.Random(rng.randrange(1 << 30)))
    while len(plan.components) != 3 or plan.marker == 0xC2:
        plan = made_plan(random.Random(rng.randrange(1 << 30)))
    sound = encode(plan, rng, extras=False)
    frame_at, marker, length = next(place for place in segments_of(sound) if place[1] in (0xC0, 0xC1))
    frame = bytearray(sound[frame_at + 4:frame_at + 2 + length])
    before, after = sound[:frame_at], sound[frame_at + 2 + length:]

    def with_frame(marker: int, body: bytes, *, ahead: bytes = b"") -> bytes:
        return before[:2] + ahead + before[2:] + segment(marker, body) + after

    made = [("adobe-rgb", with_frame(marker, bytes(frame), ahead=segment(0xEE, b"Adobe\x00\x64\x00\x00\x00\x00\x00")))]
    named = bytearray(frame)
    named[6], named[9], named[12] = ord("R"), ord("G"), ord("B")
    made.append(("named-rgb", with_frame(0xC0, bytes(named))))
    cmyk = bytearray(frame)
    cmyk[5] = 4
    cmyk += bytes((4, 0x11, 1))
    made.append(("cmyk", with_frame(0xC0, bytes(cmyk))))
    twelve = bytearray(frame)
    twelve[0] = 12
    made.append(("twelve-bit", with_frame(0xC1, bytes(twelve))))
    for marker in (0xC3, 0xC5, 0xC9, 0xCA, 0xCF):
        made.append((f"frame-{marker:x}", with_frame(marker, bytes(frame))))
    later = bytearray(frame)
    later[1:3] = b"\x00\x00"
    made.append(("height-later", with_frame(0xC0, bytes(later))))
    less = bytearray(frame)
    less[7], less[10] = 0x11, 0x22
    made.append(("gray-sampled-less", with_frame(0xC0, bytes(less))))
    two = bytearray(frame[:12])
    two[5] = 2
    made.append(("two-components", with_frame(0xC0, bytes(two))))
    return made


def segments_of(data: bytes) -> list[tuple[int, int, int]]:
    """Where each marker segment of a file is, up to its first scan's data: start, marker, length."""
    found = []
    at = 2
    while at + 4 <= len(data):
        if data[at] != 0xFF or data[at + 1] in (0xFF, 0x00, 0x01) or 0xD0 <= data[at + 1] <= 0xD9:
            at += 1
            continue
        length = struct.unpack(">H", data[at + 2:at + 4])[0]
        found.append((at, data[at + 1], length))
        at += 2 + length
    return found


def spoiled(rng: random.Random, data: bytes) -> bytes:
    """`data` with one fault: most often in the coded data, after the JPEG reader has already returned some rows."""
    how = rng.randrange(7)
    places = segments_of(data)
    scans = [at + 2 + length for at, marker, length in places if marker == 0xDA]
    coded = scans[0] if scans else 2
    changed = bytearray(data)
    if how == 0:
        return data[:rng.randrange(len(data))]
    if how in (1, 2) and coded < len(data):
        at = rng.randrange(coded, len(data))
        if how == 1:
            return data[:at]
        changed[at] = rng.randrange(256) if rng.random() < 0.5 else changed[at] ^ (1 << rng.randrange(8))
        return bytes(changed)
    restarts = [at for at in range(coded, len(data) - 1) if data[at] == 0xFF and 0xD0 <= data[at + 1] <= 0xD7]
    if how == 3 and restarts:
        at = rng.choice(restarts)
        if rng.random() < 0.5:
            changed[at + 1] = 0xD0 + (changed[at + 1] - 0xD0 + rng.randint(1, 7)) % 8
            return bytes(changed)
        return bytes(changed[:at] + changed[at + 2:])
    tables = [place for place in places if place[1] in (0xC4, 0xDB)]
    if how == 4 and tables:
        at, _, length = rng.choice(tables)
        return bytes(changed[:at] + changed[at + 2 + length:])
    if how == 5 or not places:
        at = rng.randrange(len(data))
        changed[at] ^= 1 << rng.randrange(8)
        return bytes(changed)
    at, _, length = rng.choice(places)
    changed[at + rng.randrange(2 + length)] = rng.randrange(256)
    return bytes(changed)


# ---- Running bn-jpeg ----

def run(*command: str) -> subprocess.CompletedProcess:
    return subprocess.run(command, capture_output=True, timeout=120, check=False)


def pgm_rows(path: Path, width: int) -> list[bytes]:
    data = path.read_bytes()
    parts = data.split(b"\n", 3)
    expect(parts[0] == b"P5" and parts[2] == b"255", f"{path}: not a PGM file as bn-jpeg writes one")
    columns, count = (int(number) for number in parts[1].split())
    expect(columns == width or count == 0, f"{path}: {columns} columns wide, expected {width}")
    return [parts[3][y * columns:(y + 1) * columns] for y in range(count)]


def within_a_gray(given: list[bytes], plain: list[list[float]], what: str) -> None:
    expect(len(given) == len(plain), f"{what}: bn-jpeg wrote {len(given)} rows; the second reading has {len(plain)}")
    for y, (row, wanted) in enumerate(zip(given, plain)):
        expect(len(row) == len(wanted), f"{what}: row {y} is {len(row)} pixels wide, expected {len(wanted)}")
        for x, (pixel, value) in enumerate(zip(row, wanted)):
            expect(abs(pixel - value) <= 1.0, f"{what}: pixel {x},{y} is {pixel}; the floating-point "
                                              f"inverse transform computes {value:.3f}")


def without_crc(line: str) -> str:
    """A line of bn-jpeg's with dashes for its checksum."""
    fields = line.split(" ", 2)
    return " ".join(fields[:1] + ["--------"] + fields[2:]) if len(fields) == 3 else line


def check_one(tool: str, work: Path, name: str, data: bytes, reduction: int, *, pieces: str | None = None,
              scans: str = "all") -> Reading:
    path = work / f"{name}.jpg"
    path.write_bytes(data)
    expected = read_jpeg(data, reduction, scans=scans)
    out = work / f"{name}.pgm"
    command = [tool, "read", str(path), "--reduce", str(reduction), "--out", str(out), "--scans", scans]
    if pieces:
        command += ["--pieces", pieces]
    result = run(*command)
    said = result.stdout.decode("utf-8", "replace").strip()
    expect(result.returncode == (0 if said.startswith("ok ") else 1),
           f"{name}: bn-jpeg exited with {result.returncode} after printing {said!r}: {result.stderr[-200:]!r}")
    exact = expected.reduction == 8 or not expected.rows
    if exact:
        expect(said == expected.line(), f"{name} at 1/{reduction}: bn-jpeg prints {said!r}; the second reading reports "
                                        f"{expected.line()!r}; bn-jpeg's standard error: {result.stderr[-200:]!r}")
    else:
        expect(without_crc(said) == expected.line(with_crc=False),
               f"{name} at 1/{reduction}: bn-jpeg prints {said!r}; the second reading reports "
               f"{expected.line(with_crc=False)!r}")
    if expected.header is not None and out.exists():
        width = (expected.header[0] + expected.reduction - 1) // expected.reduction
        given = pgm_rows(out, width)
        crc = 0
        for row in given:
            crc = zlib.crc32(row, crc)
        expect(said.split()[1] == f"{crc:08x}",
               f"{name}: the rows that --out wrote do not match the checksum bn-jpeg prints")
        if exact:
            expect(given == expected.rows, f"{name}: the rows that --out wrote differ from the second reading's")
        else:
            within_a_gray(given, expected.rows, f"{name} at 1/{reduction}")
    return expected


def check_header(tool: str, work: Path, name: str, data: bytes) -> None:
    path = work / f"{name}.jpg"
    path.write_bytes(data)
    expected = read_jpeg(data, rows_wanted=False)
    result = run(tool, "header", str(path))
    said = result.stdout.decode("utf-8", "replace").strip()
    if expected.header is None:
        expect(said.startswith(f"{expected.status} - - - "), f"{name}: bn-jpeg header prints {said!r}; expected "
                                                               f"{expected.status}")
        return
    width, height, kind = expected.header
    taken = min(len(data), (expected.header_bytes + INPUT_BYTES - 1) // INPUT_BYTES * INPUT_BYTES)
    wanted = f"{expected.status} {width} {height} {kind} {taken}"
    expect(said == wanted, f"{name}: bn-jpeg header prints {said!r}, expected {wanted!r}")


def plain_line(old: list[float], size: int) -> list[float]:
    """One direction of the scaling in floating point: `old` resampled to `size` values."""
    count = len(old)
    out = []
    for at in range(size):
        if size == count:
            out.append(old[at])
        elif size < count:
            start, end = at * count / size, (at + 1) * count / size
            total = 0.0
            i = int(start)
            while i < count and i < end:
                total += old[i] * (min(i + 1, end) - max(i, start))
                i += 1
            out.append(total / (end - start))
        else:
            middle = (at + 0.5) * count / size - 0.5
            if middle <= 0:
                out.append(old[0])
            elif middle >= count - 1:
                out.append(old[-1])
            else:
                before = int(middle)
                out.append(old[before] * (before + 1 - middle) + old[before + 1] * (middle - before))
    return out


def plain_scale(rows: list, width: int, height: int) -> list[list[float]]:
    across = [plain_line([float(v) for v in row], width) for row in rows]
    columns = [plain_line([across[y][x] for y in range(len(rows))], height) for x in range(width)]
    return [[columns[x][y] for x in range(width)] for y in range(height)]


def check_scaled(tool: str, work: Path, name: str, data: bytes, width: int | None, height: int | None) -> None:
    path = work / f"{name}.jpg"
    path.write_bytes(data)
    frame = read_jpeg(data, rows_wanted=False).frame
    old_width, old_height = frame.width, frame.height
    out = work / f"{name}-scaled.pgm"
    command = [tool, "read", str(path), "--out", str(out)]
    # Only the sides requested: bn-jpeg sets a side that is left out so that the picture keeps its aspect ratio.
    if width is not None:
        command += ["--width", str(width)]
    if height is not None:
        command += ["--height", str(height)]
    if width is None:
        width = max(1, (height * old_width * 2 + old_height) // (old_height * 2))
    if height is None:
        height = max(1, (width * old_height * 2 + old_width) // (old_width * 2))
    reduction = reduction_for(frame, width, height, every=True)
    expected = read_jpeg(data, reduction)
    result = run(*command)
    said = result.stdout.decode("utf-8", "replace").strip()
    fields = said.split()
    expect(result.returncode == 0 and fields[0] == "ok" and fields[-3:] == ["scaled", str(width), str(height)] and
           fields[5] == str(expected.reduction) and fields[6] == str(height) and
           " ".join(fields[7:-3]) == " ".join(expected.line(with_crc=False).split()[7:]),
           f"{name}: scaled to {width}x{height}, read at 1/{expected.reduction}, bn-jpeg prints {said!r}: "
           f"{result.stderr!r}")
    given = pgm_rows(out, width)
    plain = plain_scale(expected.rows, width, height)
    furthest = max(abs(given[y][x] - plain[y][x]) for y in range(height) for x in range(width))
    # One more rounding when the second reading's rows are not exactly the JPEG reader's.
    most = 1.0 if expected.reduction == 8 else 2.0
    expect(furthest <= most, f"{name}: scaled to {width}x{height}, a pixel differs by {furthest:.3f} gray levels "
                             "from the scaling in floating point")


def check_book(tool: str, work: Path, pictures: list[bytes]) -> int:
    book = work / "book.epub"
    names = []
    with zipfile.ZipFile(book, "w") as archive:
        archive.writestr("mimetype", "application/epub+zip", zipfile.ZIP_STORED)
        archive.writestr("OEBPS/text.xhtml", "<html/>")
        archive.writestr("OEBPS/images/not-a-jpeg.png", b"\x89PNG")
        for number, data in enumerate(pictures):
            name = f"OEBPS/images/p{number}.{('JPG', 'jpeg', 'jpg')[number % 3]}"
            archive.writestr(name, data, zipfile.ZIP_DEFLATED if number % 2 else zipfile.ZIP_STORED)
            names.append(name)
    for reduction in (8, 1):
        command = [tool, "book", str(book)] + (["--reduce", "8"] if reduction == 8 else [])
        result = run(*command)
        lines = result.stdout.decode("utf-8", "replace").splitlines()
        expect(len(lines) == len(pictures) + 1, f"book: bn-jpeg printed {len(lines)} lines for {len(pictures)} "
                                                "pictures")
        failed = 0
        most = 0
        pixels = 0
        for line, name, data in zip(lines, names, pictures):
            expected = read_jpeg(data, reduction)
            failed += expected.status != "ok"
            if expected.header is not None:
                most = max(most, expected.room)
                pixels += expected.header[0] * expected.header[1]
            if reduction == 8 or not expected.rows:
                expect(line == f"{expected.line()} {name}",
                       f"book: bn-jpeg prints {line!r}; the second reading reports {expected.line()!r}")
            else:
                expect(without_crc(line) == f"{expected.line(with_crc=False)} {name}",
                       f"book: bn-jpeg prints {line!r}; the second reading reports {expected.line(with_crc=False)!r}")
        total = sum(len(data) for data in pictures)
        expect(lines[-1] == f"jpeg_files={len(pictures)} jpeg_failed={failed} jpeg_bytes={total} "
                            f"jpeg_pixels={pixels} jpeg_most_room={most}", f"book: the last line is {lines[-1]!r}")
        expect(result.returncode == (1 if failed else 0), f"book: bn-jpeg exited with {result.returncode}")
    return len(pictures)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    counts: dict[str, int] = {}
    every = 0
    spoilt_scans = 0
    try:
        good = []
        for seed in range(160):
            rng = random.Random(seed)
            data = made_up(rng)
            reading = check_one(tool, work, f"made{seed}", data, 8, pieces=rng.choice((None, None, "1", "7")))
            expect(reading.status == "ok", f"made{seed}: the second reading reports {reading.status}")
            counts[reading.header[2]] = counts.get(reading.header[2], 0) + 1
            check_one(tool, work, f"made{seed}", data, rng.choice((1, 2, 4)))
            if reading.every_scan:
                first = check_one(tool, work, f"made{seed}", data, rng.choice((1, 8)), scans="first")
                expect(first.status == "ok" and first.reduction == 8 and not first.every_scan,
                       f"made{seed}: the second reading of its first scan reports {first.line(with_crc=False)!r}")
                every += 1
            if seed % 4 == 0:
                check_header(tool, work, f"made{seed}", data)
            good.append(data)
        unread = 0
        for name, data in refused(random.Random(5)):
            reading = check_one(tool, work, name, data, 8)
            expect(reading.status == "unsupported", f"{name}: the second reading reports {reading.status}")
            check_header(tool, work, name, data)
            unread += 1
        spoilt = 0
        for seed in range(300):
            rng = random.Random(10000 + seed)
            data = spoiled(rng, rng.choice(good))
            reading = check_one(tool, work, f"spoiled{seed}", data, 8 if seed % 3 else rng.choice((1, 2, 4)))
            if seed % 6 == 0:
                check_header(tool, work, f"spoiled{seed}", data)
            if seed % 5 == 0:
                check_one(tool, work, f"spoiled{seed}", data, 8, scans="first")
            spoilt += reading.status != "ok"
            spoilt_scans += reading.every_scan and reading.status != "ok" and reading.decoded > 0
        # Less room for rows than the picture needs.
        roomy = next(number for number, data in enumerate(good) if read_jpeg(data, 8).room > 1)
        expected = read_jpeg(good[roomy], 8)
        result = run(tool, "read", str(work / f"made{roomy}.jpg"), "--reduce", "8", "--rows", str(expected.room - 1))
        wanted = read_jpeg(good[roomy], 8, rows_given=expected.room - 1).line()
        expect(result.stdout.decode().strip() == wanted and wanted.startswith("no-room 00000000 "),
               f"rows: bn-jpeg prints {result.stdout!r}, expected {wanted!r}")
        # No memory for a progressive picture's scans.
        scanned = next(number for number, data in enumerate(good) if read_jpeg(data).every_scan)
        result = run(tool, "read", str(work / f"made{scanned}.jpg"), "--scan-room", "0")
        wanted = read_jpeg(good[scanned], scan_room=0).line()
        expect(result.stdout.decode().strip() == wanted and wanted.startswith("no-room 00000000 "),
               f"scans: bn-jpeg prints {result.stdout!r}, expected {wanted!r}")
        # More scans of Y than the JPEG reader decodes: it leaves out those past its limit.
        rng = random.Random(77)
        plane = made_plane(random.Random(4), 40, 24)
        many = Plan(40, 24, 0xC2, [(1, 1, 1, 0)], [plane], {0: made_steps(rng, 0, False)}, made_tables=True,
                    block_runs=True)
        many.scans = [([0], 0, 0, 0, 0)] + [([0], k, k, 0, 0) for k in range(1, 20)] + [([0], 20, 63, 0, 0)]
        for reduction in (1, 8):
            reading = check_one(tool, work, "many-scans", encode(many, rng, extras=False), reduction)
            wanted = (MOST_SCANS, len(many.scans) - MOST_SCANS) if reduction == 1 else (1, 0)
            expect(reading.status == "ok" and (reading.decoded, reading.left_out) == wanted,
                   f"many-scans at 1/{reduction}: the second reading reports {reading.line(with_crc=False)!r}")
        # A run of blocks that counts a block more than its restart interval has: no block of the next interval is
        # in it, so the picture reads as it does without the damage.
        rng = random.Random(78)
        plane = made_plane(random.Random(5), 48, 24)
        past = Plan(48, 24, 0xC2, [(1, 1, 1, 0)], [plane], {0: made_steps(rng, 0, False)}, made_tables=True, restart=2,
                    scans=[([0], 0, 0, 0, 0), ([0], 1, 63, 0, 1), ([0], 1, 63, 1, 0)], block_runs=True)
        sound = encode(past, random.Random(79), extras=False)
        past.run_past_restart = True
        damaged = encode(past, random.Random(79), extras=False)
        expect(damaged != sound, "run-past-restart: the damage changed nothing")
        reading = check_one(tool, work, "run-past-restart", damaged, 1)
        whole = read_jpeg(sound)
        expect(reading.status == "ok" and reading.rows == whole.rows and (reading.decoded, reading.left_out) == (3, 0),
               f"run-past-restart: the second reading reports {reading.line(with_crc=False)!r}, and without the "
               f"damage {whole.line(with_crc=False)!r}")
        books = check_book(tool, work, good[:24] + [spoiled(random.Random(7), good[3]), b"not a picture"])
        # Scaled: down, up, both at once, and with only one side requested.
        scaled = 0
        for seed in range(0, 160, 4):
            rng = random.Random(20000 + seed)
            width = rng.choice((1, 3, rng.randint(1, 40), rng.randint(40, 120)))
            height = rng.choice((1, 2, rng.randint(1, 40), rng.randint(40, 90)))
            check_scaled(tool, work, f"made{seed}", good[seed], width, height)
            scaled += 1
        check_scaled(tool, work, "made1", good[1], 57, None)
        check_scaled(tool, work, "made2", good[2], None, 33)
    except Failure as failure:
        print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print(f"jpeg_tool: {len(good)} pictures ({', '.join(f'{n} {k}' for k, n in sorted(counts.items()))}) read as the "
          f"second reading reads them, {every} of them by every scan and by the first alone; {unread} of unsupported "
          f"kinds rejected after reading their header; {spoilt} damaged ones rejected with the second reading's "
          f"status, {spoilt_scans} of them among scans read in step; {books} pictures in a book; {scaled + 2} "
          "scaled to within one or two gray levels of the scaling in floating point.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
