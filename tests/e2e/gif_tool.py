#!/usr/bin/env python3
"""End-to-end check of bn-gif, and through it of the GIF reader, run by CTest.

This test compares bn-gif with an independent Python decoder of the same
pictures that shares none of its code: it parses the whole file at once,
decodes its codes with a table of whole strings, and builds the screen a row
at a time, by the rules that GifReader's header (draw/gif.h) states.

The test's own encoder generates random pictures: of every code size, with a
global color table, a local one or none, a color that marks transparent
pixels ("none"), extensions for the decoder to skip, an image that fills the
screen or lies anywhere on it or past it, clear codes where encoders put
them and elsewhere, a code table left full, no end code, and data in blocks
of every length. For each:

  - `bn-gif read` must report what the Python decoder reports: how decoding
    ended, the checksum of the gray output, the header, the rows, the room
    that the rows need, and the extensions skipped; given the file in pieces
    of one byte or of seven, it must report the same;
  - `bn-gif read --out` must write the rows as the Python decoder has them;
  - `bn-gif header` must read the header, and nothing beyond it.

Then the same pictures damaged: cut short anywhere, with a byte changed,
with the image marked interlaced, with a code size that GIF does not have,
and with codes that cannot occur. bn-gif must end each as the Python decoder
does, with the same rows.

The test also reads an EPUB-like ZIP file of pictures with `bn-gif book`,
and scales some of the pictures up and down through the firmware's scaler,
with every new pixel within one gray level of the PNG test's computation in
real numbers.

tools/check-books.py also compares bn-gif with this Python decoder on real
books (read_gif).

usage: gif_tool.py BN_GIF WORK_DIR
"""

from __future__ import annotations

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

import png_tool  # noqa: E402
from support import Failure, expect  # noqa: E402

MOST_CODES = 4096


# ---- The Python decoder ----

def gray_of(red: int, green: int, blue: int) -> int:
    return (77 * red + 150 * green + 29 * blue + 128) >> 8


@dataclass
class Reading:
    status: str = "ok"
    header: tuple[int, int, str, int] | None = None  # Width, height, version, the global table's entries.
    rows: list[bytes] = field(default_factory=list)
    room: int = 0
    passed: int = 0
    header_bytes: int = 0  # How much of the file the header alone occupies.

    def crc(self) -> int:
        crc = 0
        for row in self.rows:
            crc = zlib.crc32(row, crc)
        return crc

    def line(self) -> str:
        """The line `bn-gif read` prints for this reading."""
        if self.header is None:
            return f"{self.status} {self.crc():08x} - - - - 0 0 {self.passed}"
        width, height, version, colours = self.header
        return (f"{self.status} {self.crc():08x} {width} {height} {version} {colours} {len(self.rows)} {self.room} "
                f"{self.passed}")


class Ended(Exception):
    """The file ends where decoding needs more of it."""


def read_gif(data: bytes, *, rows_wanted: bool = True, room: int | None = None) -> Reading:
    """What GifReader should produce from `data`: with `rows_wanted`, given `room` bytes for its row (by default,
    what the picture needs) and whole tables; without it, the header alone."""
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
        """The current row is complete: returns True while the screen has more rows."""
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
    """Decodes the image's codes into the screen's rows: returns True if every pixel arrived, and False if decoding
    ended (with its status set) or the screen did. It converts each row of the image to gray as a whole, through a
    table of 256 grays."""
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
    shown = max(0, min(image_width, len(row) - left))  # How much of a row of the image is on the screen.
    pending = bytearray()  # Indices of the current row of the image.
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


# ---- Generated pictures, and damaged ones ----

def lzw(indices: bytes, size: int, rng: random.Random) -> bytes:
    """GIF's LZW, with clear codes and the end code where `rng` chooses to put them or leave them out."""
    clear_first = rng.random() < 0.9
    clear_when_full = rng.random() < 0.7
    clear_after = rng.choice((0, 0, 0, 1, 2, 5, 50, 1000))
    end_code = rng.random() < 0.9
    clear = 1 << size
    width, next_code, table = size + 1, clear + 2, {}
    bits, count, out = 0, 0, bytearray()
    since = 0

    def put(code: int) -> None:
        nonlocal bits, count
        bits |= code << count
        count += width
        while count >= 8:
            out.append(bits & 0xFF)
            bits >>= 8
            count -= 8

    def reset() -> None:
        nonlocal width, next_code, table, since
        put(clear)
        width, next_code, table, since = size + 1, clear + 2, {}, 0

    if clear_first:
        put(clear)
    if indices:
        current = indices[0]
        for pixel in indices[1:]:
            if (current, pixel) in table:
                current = table[(current, pixel)]
                continue
            put(current)
            since += 1
            if next_code < MOST_CODES:
                table[(current, pixel)] = next_code
                next_code += 1
                if next_code > (1 << width) and width < 12:
                    width += 1
            elif clear_when_full:
                reset()
            if clear_after and since >= clear_after:
                reset()
            current = pixel
        put(current)
    if end_code:
        put(clear + 1)
    if count:
        out.append(bits & 0xFF)
    return bytes(out)


def blocks(data: bytes, rng: random.Random) -> bytes:
    """`data` in blocks of lengths `rng` chooses, and the block of nothing that ends them."""
    out = bytearray()
    at = 0
    most = rng.choice((1, 2, 7, 64, 200, 255, 255))
    while at < len(data):
        length = rng.randint(1, most)
        out.append(len(data[at:at + length]))
        out += data[at:at + length]
        at += length
    out.append(0)
    return bytes(out)


def table_bytes(rng: random.Random, entries: int) -> bytes:
    return rng.randbytes(3 * entries)


def made_up(rng: random.Random) -> bytes:
    width = rng.choice((1, 2, rng.randint(1, 60), rng.randint(60, 130)))
    height = rng.choice((1, 3, rng.randint(1, 50), rng.randint(50, 90)))
    bits = rng.randint(0, 7)
    has_global = rng.random() < 0.85
    out = bytearray(rng.choice((b"GIF89a", b"GIF89a", b"GIF87a")))
    out += struct.pack("<HHBBB", width, height, (0xF0 | bits) if has_global else 0x70, rng.randrange(256),
                       rng.randrange(256))
    if has_global:
        out += table_bytes(rng, 2 << bits)
    for _ in range(rng.choice((0, 0, 1, 2, 4))):
        kind = rng.randrange(5)
        if kind == 0:
            out += b"\x21\xf9\x04" + bytes([rng.randrange(4), 0, 0, rng.randrange(256), 0])
        elif kind == 1:
            out += b"\x21\xfe" + blocks(rng.randbytes(rng.randint(1, 600)), rng)
        elif kind == 2:
            out += b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00"
        elif kind == 3:
            out += b"\x21\x01\x0c" + bytes(12) + blocks(b"text", rng)
        else:
            out += bytes([0x21, rng.randrange(256)]) + blocks(rng.randbytes(rng.randint(0, 40)), rng)[-1:]
    place = rng.randrange(6)
    if place < 3:
        left, top, image_width, image_height = 0, 0, width, height
    elif place == 3:
        left, top = rng.randint(0, width), rng.randint(0, height)
        image_width, image_height = rng.randint(1, width), rng.randint(1, height)
    elif place == 4:
        left, top = rng.randint(0, width + 5), rng.randint(0, height + 5)
        image_width, image_height = rng.randint(1, 40), rng.randint(1, 40)
    else:
        left, top = rng.randint(0, width), rng.randint(0, height)
        image_width, image_height = rng.choice(((0, rng.randint(1, 9)), (rng.randint(1, 9), 0)))
    own = rng.random() < 0.2
    own_bits = rng.randint(0, 7)
    out += b"\x2c" + struct.pack("<HHHHB", left, top, image_width, image_height, (0x80 | own_bits) if own else 0)
    if own:
        out += table_bytes(rng, 2 << own_bits)
    colours = 1 << rng.randint(1, 8)
    size = max(2, (colours - 1).bit_length())
    if rng.random() < 0.2:
        size = rng.randint(size, 8)
    indices = bytearray()
    index = 0
    runs = rng.choice((2, 4, 30))
    for _ in range(image_width * image_height):
        if rng.randrange(runs) == 0:
            index = rng.randrange(colours)
        indices.append(index)
    out.append(size)
    out += blocks(lzw(bytes(indices), size, rng), rng)
    out += b"\x3b"
    return bytes(out)


def spoiled(rng: random.Random, data: bytes) -> bytes:
    """`data` damaged in one way. The screen's size stays as it is, so that no decoder has to produce gigabytes."""
    way = rng.randrange(6)
    if way == 0:
        return data[:rng.randint(0, len(data) - 1)]
    if way == 1:
        at = rng.randint(10, len(data) - 1)
        return data[:at] + bytes([rng.randrange(256)]) + data[at + 1:]
    if way == 2:
        at = rng.randint(10, len(data) - 1)
        return data[:at] + bytes([data[at] ^ (1 << rng.randrange(8))]) + data[at + 1:]
    image = image_at(data)
    if image is None:
        return data[:-1]
    if way == 3:
        return data[:image + 9] + bytes([data[image + 9] | 0x40]) + data[image + 10:]
    code_size = image + 10 + ((6 << (data[image + 9] & 7)) if data[image + 9] & 0x80 else 0)
    if way == 4:
        return data[:code_size] + bytes([rng.choice((0, 1, 9, 12, 255))]) + data[code_size + 1:]
    # Codes at random in place of the image's.
    size = data[code_size]
    noise = rng.randbytes(rng.randint(1, 300))
    return data[:code_size + 1] + bytes([min(255, len(noise))]) + noise[:255] + b"\x00\x3b"


def image_at(data: bytes) -> int | None:
    """Where the first image's descriptor begins, walking through the blocks before it as a decoder does."""
    pos = 13 + ((6 << (data[10] & 7)) if data[10] & 0x80 else 0)
    while pos < len(data):
        if data[pos] == 0x2C:
            return pos if pos + 10 <= len(data) else None
        if data[pos] != 0x21 or pos + 2 > len(data):
            return None
        pos += 2
        while pos < len(data) and data[pos] != 0:
            pos += data[pos] + 1
        pos += 1
    return None


# ---- Running bn-gif ----

def run(*command: str) -> subprocess.CompletedProcess:
    return subprocess.run(command, capture_output=True, timeout=120, check=False)


def check_one(tool: str, work: Path, name: str, data: bytes, *, pieces: str | None = None) -> Reading:
    path = work / f"{name}.gif"
    path.write_bytes(data)
    expected = read_gif(data)
    out = work / f"{name}.pgm"
    command = [tool, "read", str(path), "--out", str(out)]
    if pieces:
        command += ["--pieces", pieces]
    result = run(*command)
    said = result.stdout.decode("utf-8", "replace").strip()
    expect(result.returncode == (0 if said.startswith("ok ") else 1),
           f"{name}: bn-gif exited with {result.returncode} after printing {said!r}: {result.stderr[-200:]!r}")
    expect(said == expected.line(), f"{name}: bn-gif prints {said!r}; the Python decoder reports {expected.line()!r}; "
                                    f"bn-gif's standard error: {result.stderr[-200:]!r}")
    if expected.header:
        expect(png_tool.pgm_rows(out, expected.header[0]) == expected.rows,
               f"{name}: the rows that --out wrote differ from the Python decoder's")
    return expected


def check_header(tool: str, work: Path, name: str, data: bytes) -> None:
    path = work / f"{name}.gif"
    path.write_bytes(data)
    expected = read_gif(data, rows_wanted=False)
    result = run(tool, "header", str(path))
    said = result.stdout.decode("utf-8", "replace").strip()
    if expected.header is None:
        wanted = f"{expected.status} - - - - {expected.header_bytes}"
    else:
        width, height, version, colours = expected.header
        wanted = f"ok {width} {height} {version} {colours} {expected.header_bytes}"
    expect(said == wanted, f"{name}: bn-gif header prints {said!r}, expected {wanted!r}")


def check_scaled(tool: str, work: Path, name: str, data: bytes, width: int, height: int) -> None:
    path = work / f"{name}.gif"
    path.write_bytes(data)
    expected = read_gif(data)
    out = work / f"{name}-scaled.pgm"
    result = run(tool, "read", str(path), "--out", str(out), "--width", str(width), "--height", str(height))
    said = result.stdout.decode("utf-8", "replace").strip()
    fields = said.split()
    expect(result.returncode == 0 and fields[0] == "ok" and fields[-3:] == ["scaled", str(width), str(height)] and
           fields[6] == str(height), f"{name}: scaled to {width}x{height}, bn-gif prints {said!r}: {result.stderr!r}")
    given = png_tool.pgm_rows(out, width)
    plain = png_tool.plain_scale(expected.rows, width, height)
    furthest = max(abs(given[y][x] - plain[y][x]) for y in range(height) for x in range(width))
    expect(furthest <= 1.0, f"{name}: scaled to {width}x{height}, a pixel differs by {furthest:.3f} gray levels "
                            "from the computation in real numbers")


def check_book(tool: str, work: Path, pictures: list[bytes]) -> int:
    book = work / "book.epub"
    names = []
    with zipfile.ZipFile(book, "w") as archive:
        archive.writestr("mimetype", "application/epub+zip", zipfile.ZIP_STORED)
        archive.writestr("OEBPS/text.xhtml", "<html/>")
        for number, data in enumerate(pictures):
            name = f"OEBPS/images/p{number}.{'GIF' if number % 5 == 0 else 'gif'}"
            archive.writestr(name, data, zipfile.ZIP_DEFLATED if number % 2 else zipfile.ZIP_STORED)
            names.append(name)
    result = run(tool, "book", str(book))
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    expect(len(lines) == len(pictures) + 1, f"book: bn-gif printed {len(lines)} lines for {len(pictures)} pictures")
    failed = 0
    most = 0
    for line, name, data in zip(lines, names, pictures):
        expected = read_gif(data)
        failed += expected.status != "ok"
        most = max(most, expected.room)
        expect(line == f"{expected.line()} {name}",
               f"book: bn-gif prints {line!r}; the Python decoder reports {expected.line()!r}")
    expect(lines[-1].startswith(f"gif_files={len(pictures)} gif_failed={failed} ") and
           lines[-1].endswith(f" gif_most_room={most}"), f"book: the last line is {lines[-1]!r}")
    expect(result.returncode == (1 if failed else 0), f"book: bn-gif exited with {result.returncode}")
    return len(pictures)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        good = []
        transparent = 0
        for seed in range(300):
            rng = random.Random(seed)
            data = made_up(rng)
            reading = check_one(tool, work, f"made{seed}", data, pieces=rng.choice((None, None, "1", "7")))
            expect(reading.status in ("ok", "truncated"), f"made{seed}: the Python decoder reports {reading.status}")
            transparent += b"\x21\xf9\x04\x01" in data or b"\x21\xf9\x04\x03" in data
            if seed % 4 == 0:
                check_header(tool, work, f"made{seed}", data)
            good.append(data)
        endings: dict[str, int] = {}
        for seed in range(500):
            rng = random.Random(10000 + seed)
            data = spoiled(rng, rng.choice(good))
            reading = check_one(tool, work, f"spoiled{seed}", data, pieces=rng.choice((None, "1", "13")))
            if seed % 5 == 0:
                check_header(tool, work, f"spoiled{seed}", data)
            endings[reading.status] = endings.get(reading.status, 0) + 1
        # Less room for its row than the picture needs.
        expected = read_gif(good[0])
        result = run(tool, "read", str(work / "made0.gif"), "--rows", str(expected.room - 1))
        wanted = read_gif(good[0], room=expected.room - 1).line()
        expect(result.stdout.decode().strip() == wanted, f"rows: bn-gif prints {result.stdout!r}, expected {wanted!r}")
        books = check_book(tool, work, good[:30] + [spoiled(random.Random(7), good[3]), b"not a picture"])
        # Scaled: smaller, larger, and both at once.
        scaled = 0
        for seed in range(0, 300, 7):
            if read_gif(good[seed]).status != "ok":
                continue
            rng = random.Random(20000 + seed)
            check_scaled(tool, work, f"made{seed}", good[seed], rng.choice((1, rng.randint(1, 40), rng.randint(40, 150))),
                         rng.choice((1, rng.randint(1, 40), rng.randint(40, 120))))
            scaled += 1
    except Failure as failure:
        print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print(f"gif_tool: {len(good)} pictures ({transparent} with a transparent color) read as the Python decoder reads "
          f"them; 500 damaged ones ended with the decoder's status "
          f"({', '.join(f'{n} {s}' for s, n in sorted(endings.items()))}); "
          f"{books} pictures in a book; {scaled} scaled to within a gray level of the computation in real numbers.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
