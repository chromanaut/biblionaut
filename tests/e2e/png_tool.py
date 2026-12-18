#!/usr/bin/env python3
"""End-to-end check of bn-png, and through it of the PNG reader, run by CTest.

This test compares bn-png with an independent Python decoder of the same
pictures that shares none of its code (reference/png.py).

The test generates random pictures of every color type and depth that PNG
has, with palettes, transparency of each kind, chunks for the decoder to
skip (some with wrong checksums), and data split into chunks of many sizes.
For each:

  - `bn-png read` must report what the Python decoder reports: how decoding
    ended, the checksum of the gray output, the header, the rows, the room
    that the rows need, and the chunks skipped; given the file in pieces of
    one byte or of seven, it must report the same;
  - `bn-png read --out` must write the rows as the Python decoder has them;
  - `bn-png header` must read the header, and nothing beyond it.

Then the same pictures damaged: cut short anywhere, with a byte changed and
the checksums corrected afterward, with a chunk's checksum wrong, and with
the data corrupted. Where decoding can fail in only one way, bn-png must fail
that way, with the same rows before the failure. Where the point at which it
stops depends on how far the inflater has read ahead (a wrong checksum on a
chunk of data, data that zlib refuses), the rows that it produced must be the
Python decoder's, as far as they go. Where the data before a faulty chunk
holds every row, bn-png must also end in that chunk's fault, because it
reads the rest of the data after the last row. Its inflater may reject a
long run of empty blocks before it reaches that row, even where zlib accepts
the stream.

It also reads an EPUB-like ZIP file of pictures with `bn-png book`.

It also reads some of the undamaged pictures scaled up, down, or both at
once (`--width`, `--height`), through the firmware's scaler: every new pixel
must be within one gray level of a computation in real numbers from the
Python decoder's rows, which takes one axis at a time and makes each new
pixel the average of the old pixels that it covers or a blend of the two
nearest its center.

tools/check-books.py also compares bn-png with this Python decoder on real
books (read_png).

usage: png_tool.py BN_PNG WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from reference.png import DEPTHS, SAMPLES, SIGNATURE, Reading, read_png, samples  # noqa: E402
from support import Failure, expect  # noqa: E402

# ---- Making pictures ----

def chunk(name: bytes, body: bytes, *, spoil: bool = False) -> bytes:
    crc = zlib.crc32(name + body) ^ (1 if spoil else 0)
    return struct.pack(">I", len(body)) + name + body + struct.pack(">I", crc)


def paeth(left: int, up: int, corner: int) -> int:
    guess = left + up - corner
    to_left, to_up, to_corner = abs(guess - left), abs(guess - up), abs(guess - corner)
    if to_left <= to_up and to_left <= to_corner:
        return left
    return up if to_up <= to_corner else corner


def filtered(rows: list[bytes], back: int, kinds: list[int]) -> bytes:
    """The rows as PNG stores them: each with its filter byte, filtered."""
    out = bytearray()
    above = bytes(len(rows[0]))
    for y, row in enumerate(rows):
        kind = kinds[y % len(kinds)]
        out.append(kind)
        for at, value in enumerate(row):
            left = row[at - back] if at >= back else 0
            corner = above[at - back] if at >= back else 0
            predicted = (0, left, above[at], (left + above[at]) >> 1, paeth(left, above[at], corner))[kind]
            out.append((value - predicted) & 255)
        above = row
    return bytes(out)


def data_chunks(stream: bytes, piece: int, empty: int) -> bytes:
    """`stream` in IDAT chunks of `piece` bytes, with `empty` empty ones between."""
    out = bytearray()
    at = 0
    while True:
        out += chunk(b"IDAT", stream[at:at + piece])
        at += piece
        if at >= len(stream):
            return bytes(out)
        for _ in range(empty):
            out += chunk(b"IDAT", b"")


def made_up(rng: random.Random) -> bytes:
    """A picture of a randomly chosen color type and depth, with the chunks that
    may come with it."""
    colour = rng.choice(list(DEPTHS))
    depth = rng.choice(DEPTHS[colour])
    width = rng.choice((1, 2, 3, 5, 8, 9, rng.randint(1, 70)))
    height = rng.randint(1, 24)
    stride = (width * SAMPLES[colour] * depth + 7) // 8
    rows = [rng.randbytes(stride) for _ in range(height)]
    if rng.random() < 0.3 and depth == 8:
        # A few values repeated, so that pixels match transparency keys and
        # palette entries.
        rows = [bytes(rng.choice((0, 7, 200, 255)) for _ in range(stride)) for _ in range(height)]
    back = max(1, SAMPLES[colour] * depth // 8)
    before = bytearray()
    if rng.random() < 0.3:
        before += chunk(b"gAMA", struct.pack(">I", 45455))
    if rng.random() < 0.2:
        before += chunk(b"tEXt", b"Comment\x00made up", spoil=rng.random() < 0.5)
    if colour == 3:
        entries = rng.randint(1, 1 << depth)
        if rng.random() < 0.2:
            # Alphas before the palette, which the decoder skips.
            before += chunk(b"tRNS", bytes(rng.randint(0, 255) for _ in range(rng.randint(0, entries))))
        before += chunk(b"PLTE", rng.randbytes(3 * entries))
        if rng.random() < 0.6:
            count = rng.randint(0, entries + (1 if rng.random() < 0.2 else 0))
            before += chunk(b"tRNS", rng.randbytes(count), spoil=rng.random() < 0.1)
    elif colour in (0, 2) and rng.random() < 0.6:
        count = SAMPLES[colour]
        if rng.random() < 0.7:
            # The first pixel's samples, so that some pixel is transparent ("none").
            if depth < 8:
                key = samples(rows[0], depth, 1)
            elif depth == 8:
                key = list(rows[0][:count])
            else:
                key = list(struct.unpack(f">{count}H", rows[0][:2 * count]))
        else:
            key = [rng.randint(0, 65535) for _ in range(count)]
        body = struct.pack(f">{count}H", *key)
        if rng.random() < 0.1:
            body += b"\x00"
        before += chunk(b"tRNS", body)
        if rng.random() < 0.1:
            before += chunk(b"tRNS", body)
    elif colour in (2, 6) and rng.random() < 0.2:
        before += chunk(b"PLTE", rng.randbytes(3 * rng.randint(1, 4)))
    kinds = [rng.randint(0, 4) for _ in range(rng.randint(1, 5))]
    stream = zlib.compress(filtered(rows, back, kinds), rng.choice((0, 1, 6, 9)))
    piece = rng.choice((1, 3, 50, 1000, len(stream)))
    empty = rng.choice((0, 0, 0, 1, 2))
    header = chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, colour, 0, 0, 0))
    end = chunk(b"IEND", b"") if rng.random() < 0.9 else b""
    return SIGNATURE + header + bytes(before) + data_chunks(stream, piece, empty) + end


def chunks_of(data: bytes) -> list[tuple[int, int]]:
    """Where each whole chunk of a file is: its start, and its length."""
    found = []
    pos = 8
    while pos + 12 <= len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        if pos + 12 + length > len(data):
            break
        found.append((pos, length))
        pos += 12 + length
    return found


def spoiled(rng: random.Random, data: bytes) -> bytes:
    """`data` with one thing wrong with it."""
    how = rng.randrange(5)
    places = chunks_of(data)
    if how == 0 or not places:
        return data[:rng.randrange(len(data))]
    pos, length = rng.choice(places)
    changed = bytearray(data)
    if how == 1 or length == 0:
        # A bit flipped in the chunk's start or its body, without correcting its
        # checksum.
        at = pos + rng.randrange(8 + length)
        changed[at] ^= 1 << rng.randrange(8)
        return bytes(changed)
    if how == 4:
        # A bit flipped in the chunk's checksum, which leaves its data as it
        # was.
        at = pos + 8 + length + rng.randrange(4)
        changed[at] ^= 1 << rng.randrange(8)
        return bytes(changed)
    # A byte of its body changed, with its checksum corrected, so that
    # PngReader goes on to decode what the byte holds.
    at = pos + 8 + rng.randrange(length)
    changed[at] = rng.randrange(256) if how == 2 else changed[at] ^ (1 << rng.randrange(8))
    crc = zlib.crc32(bytes(changed[pos + 4:pos + 8 + length]))
    changed[pos + 8 + length:pos + 12 + length] = struct.pack(">I", crc)
    return bytes(changed)


# ---- Running bn-png ----

def run(*command: str) -> subprocess.CompletedProcess:
    return subprocess.run(command, capture_output=True, timeout=120, check=False)


def pgm_rows(path: Path, width: int) -> list[bytes]:
    data = path.read_bytes()
    parts = data.split(b"\n", 3)
    expect(parts[0] == b"P5" and parts[2] == b"255", f"{path}: not a PGM file as bn-png writes one")
    columns, count = (int(number) for number in parts[1].split())
    expect(columns == width or count == 0, f"{path}: {columns} columns wide, expected {width}")
    return [parts[3][y * columns:(y + 1) * columns] for y in range(count)]


def check_one(tool: str, work: Path, name: str, data: bytes, *, pieces: str | None = None) -> Reading:
    path = work / f"{name}.png"
    path.write_bytes(data)
    expected = read_png(data)
    out = work / f"{name}.pgm"
    command = [tool, "read", str(path), "--out", str(out)]
    if pieces:
        command += ["--pieces", pieces]
    result = run(*command)
    said = result.stdout.decode("utf-8", "replace").strip()
    expect(result.returncode == (0 if said.startswith("ok ") else 1),
           f"{name}: bn-png exited with {result.returncode} after printing {said!r}: {result.stderr[-200:]!r}")
    if expected.exact:
        expect(said == expected.line(), f"{name}: bn-png prints {said!r}; the Python decoder reports "
                                        f"{expected.line()!r}; bn-png's standard error: {result.stderr[-200:]!r}")
    else:
        # bn-png may have read further, or not as far: the rows must agree
        # as far as both go, and bn-png may report the picture whole only if
        # it produced every row.
        width = expected.header[0] if expected.header else 0
        given = pgm_rows(out, width) if out.exists() and expected.header else []
        common = min(len(given), len(expected.rows))
        expect(given[:common] == expected.rows[:common],
               f"{name}: rows differ from the Python decoder's: bn-png prints {said!r}, the decoder "
               f"{expected.line()!r}")
        expect(not said.startswith("ok ") or (expected.header is not None and len(given) == expected.header[1]),
               f"{name}: bn-png reports the picture whole with too few rows: {said!r}")
        expect(expected.agrees_with_chunk_failure(said),
               f"{name}: bn-png prints {said!r}; the Python decoder reports {expected.status} after every row")
    if expected.exact and expected.header and out.exists():
        expect(pgm_rows(out, expected.header[0]) == expected.rows,
               f"{name}: the rows that --out wrote differ from the Python decoder's")
    return expected


def check_header(tool: str, work: Path, name: str, data: bytes) -> None:
    path = work / f"{name}.png"
    path.write_bytes(data)
    expected = read_png(data, rows_wanted=False)
    result = run(tool, "header", str(path))
    said = result.stdout.decode("utf-8", "replace").strip()
    if expected.header is None:
        expect(said.startswith(f"{expected.status} - "),
               f"{name}: bn-png header prints {said!r}; expected {expected.status}")
        return
    width, height, kind, depth = expected.header
    wanted = f"ok {width} {height} {kind} {depth} {1 if expected.interlaced else 0} {expected.header_bytes}"
    expect(said == wanted, f"{name}: bn-png header prints {said!r}, expected {wanted!r}")


def plain_line(old: list[float], size: int) -> list[float]:
    """One axis of the computation in real numbers: `old` scaled to `size`
    samples."""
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


def plain_scale(rows: list[bytes], width: int, height: int) -> list[list[float]]:
    across = [plain_line([float(v) for v in row], width) for row in rows]
    columns = [plain_line([across[y][x] for y in range(len(rows))], height) for x in range(width)]
    return [[columns[x][y] for x in range(width)] for y in range(height)]


def check_scaled(tool: str, work: Path, name: str, data: bytes, width: int | None, height: int | None) -> None:
    path = work / f"{name}.png"
    path.write_bytes(data)
    expected = read_png(data)
    old_width, old_height = expected.header[0], expected.header[1]
    out = work / f"{name}-scaled.pgm"
    command = [tool, "read", str(path), "--out", str(out)]
    # Only the sides requested: when a side is left out, bn-png keeps the
    # picture's aspect ratio.
    if width is not None:
        command += ["--width", str(width)]
    if height is not None:
        command += ["--height", str(height)]
    if width is None:
        width = max(1, (height * old_width * 2 + old_height) // (old_height * 2))
    if height is None:
        height = max(1, (width * old_height * 2 + old_width) // (old_width * 2))
    result = run(*command)
    said = result.stdout.decode("utf-8", "replace").strip()
    fields = said.split()
    expect(result.returncode == 0 and fields[0] == "ok" and fields[-3:] == ["scaled", str(width), str(height)] and
           fields[6] == str(height), f"{name}: scaled to {width}x{height}, bn-png prints {said!r}: {result.stderr!r}")
    given = pgm_rows(out, width)
    plain = plain_scale(expected.rows, width, height)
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
            name = f"OEBPS/images/p{number}.{'PNG' if number % 5 == 0 else 'png'}"
            archive.writestr(name, data, zipfile.ZIP_DEFLATED if number % 2 else zipfile.ZIP_STORED)
            names.append(name)
    result = run(tool, "book", str(book))
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    expect(len(lines) == len(pictures) + 1, f"book: bn-png printed {len(lines)} lines for {len(pictures)} pictures")
    failed = 0
    most = 0
    for line, name, data in zip(lines, names, pictures):
        expected = read_png(data)
        failed += expected.status != "ok"
        most = max(most, expected.room)
        if expected.exact:
            expect(line == f"{expected.line()} {name}",
                   f"book: bn-png prints {line!r}; the Python decoder reports {expected.line()!r}")
    expect(lines[-1].startswith(f"png_files={len(pictures)} png_failed={failed} ") and
           lines[-1].endswith(f" png_most_room={most}"), f"book: the last line is {lines[-1]!r}")
    expect(result.returncode == (1 if failed else 0), f"book: bn-png exited with {result.returncode}")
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
    try:
        good = []
        for seed in range(400):
            rng = random.Random(seed)
            data = made_up(rng)
            reading = check_one(tool, work, f"made{seed}", data, pieces=rng.choice((None, None, "1", "7")))
            expect(reading.status == "ok", f"made{seed}: the Python decoder reports {reading.status}")
            counts[reading.header[2]] = counts.get(reading.header[2], 0) + 1
            if seed % 4 == 0:
                check_header(tool, work, f"made{seed}", data)
            good.append(data)
        spoilt = 0
        not_exact = 0
        ends_known = 0
        for seed in range(600):
            rng = random.Random(10000 + seed)
            data = spoiled(rng, rng.choice(good))
            reading = check_one(tool, work, f"spoiled{seed}", data)
            if seed % 6 == 0:
                check_header(tool, work, f"spoiled{seed}", data)
            spoilt += reading.status != "ok"
            not_exact += not reading.exact
            ends_known += reading.status_known
        # The inflater accepts 16 consecutive empty DEFLATE blocks and rejects
        # the 17th before reaching the faulty CRC. Python's zlib accepts both.
        stream = zlib.compress(b"\x00\x33")
        for empty in (16, 17):
            padded = stream[:2] + b"\x00\x00\x00\xff\xff" * empty + stream[2:]
            data = (SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 0, 0, 0, 0)) +
                    chunk(b"IDAT", padded, spoil=True) + chunk(b"IEND", b""))
            reading = check_one(tool, work, f"empty{empty}", data)
            expect(reading.status_known and reading.status == "bad-checksum",
                   f"empty{empty}: the Python decoder did not reach the faulty CRC")
        # Interlaced: bn-png reads the header and rejects the rows.
        interlaced = (SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 0, 0, 0, 1)) +
                      data_chunks(zlib.compress(bytes(20)), 100, 0) + chunk(b"IEND", b""))
        check_one(tool, work, "interlaced", interlaced)
        check_header(tool, work, "interlaced", interlaced)
        # Less room for rows than the picture needs.
        expected = read_png(good[0])
        result = run(tool, "read", str(work / "made0.png"), "--rows", str(expected.room - 1))
        width, height, kind, depth = expected.header
        wanted = f"no-room 00000000 {width} {height} {kind} {depth} 0 {expected.room} 0 0"
        expect(result.stdout.decode().strip() == wanted, f"rows: bn-png prints {result.stdout!r}, expected {wanted!r}")
        books = check_book(tool, work, good[:30] + [spoiled(random.Random(7), good[3]), b"not a picture"])
        # Scaled: smaller, larger, both at once, and one side requested.
        scaled = 0
        for seed in range(0, 400, 5):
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
    print(f"png_tool: {len(good)} pictures ({', '.join(f'{n} {k}' for k, n in sorted(counts.items()))}) read as the "
          f"Python decoder reads them; {spoilt} damaged ones rejected with the decoder's status, {not_exact} of them "
          f"where only the rows could be compared, and for {ends_known} of those how the reading ends; {books} "
          f"pictures in a book; {scaled + 2} scaled to within a gray "
          "level of the computation in real numbers.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
