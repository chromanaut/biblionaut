"""The seeds of the fuzz target picture_cache
(tests/fuzz/picture_cache_fuzz.cpp).

Its input: byte 0 (which checksums the target corrects, the rows per call, the
memory, and whether reads resume), byte 1 (whether the rest is the whole file,
or where the newest picture is), then a file of the cache, or its pictures.
"""

from __future__ import annotations

import random
import struct
import zlib

from .registry import write

SECTOR = 512
FIRST = 2 * SECTOR  # The offset of a file's first picture, after its header and its lists.
LISTS = 128
OWNER = 0x0123456789ABCDEF


def picture(width: int, height: int, levels: int, turn: int, rows: bytes, before: int = 0,
            unlisted: bool = False, number: int = 5, original: tuple[int, int] = (0, 0)) -> bytes:
    """Returns a picture as the cache writes it: the header's sector, and then
    the rows, filled up to the end of a sector."""
    header = bytearray(SECTOR)
    header[0:4] = b"BNPC"
    struct.pack_into("<HHHHBBH", header, 4, 1, levels, width, height, turn, 1 if unlisted else 0, number)
    struct.pack_into("<QIIII", header, 16, 0x0123456789ABCDEF, 4096, 77, zlib.crc32(rows), before)
    struct.pack_into("<II", header, 40, *original)
    struct.pack_into("<I", header, 48, zlib.crc32(bytes(header[:48])))
    return bytes(header) + rows + bytes(-len(rows) % SECTOR)


def whole_file(pictures: bytes, newest: int, number: int = 5, owner: int = OWNER) -> bytes:
    """Returns a whole file in which only one list has a picture."""
    header = bytearray(SECTOR)
    header[0:4] = b"BNPF"
    struct.pack_into("<HHIIQ", header, 4, 1, 0, LISTS, 0, owner)
    struct.pack_into("<I", header, 24, zlib.crc32(bytes(header[:24])))
    lists = bytearray(4 * LISTS)
    struct.pack_into("<I", lists, 4 * number, newest)
    return bytes(header) + bytes(lists) + pictures


def newest_at(offset: int) -> int:
    """Returns byte 1 for pictures whose newest begins `offset` bytes into them."""
    return (offset // 128) << 1


def make() -> None:
    numbers = random.Random(64)
    for name, width, height, levels in (("two-levels", 20, 10, 2), ("four-levels", 13, 7, 4),
                                        ("sixteen-levels", 9, 4, 16), ("gray", 5, 3, 256), ("one-row", 300, 1, 2)):
        bits = 1 if levels <= 2 else 2 if levels <= 4 else 4 if levels <= 16 else 8
        row_bytes = (width * bits + 7) // 8
        rows = bytes(numbers.randrange(256) for _ in range(row_bytes * height))
        kept = picture(width, height, levels, 1, rows)
        write("picture_cache", name, bytes([0b00011, 0]) + kept)
        write("picture_cache", name + "-whole-file", bytes([0b10100, 1]) + whole_file(kept, FIRST))
    # If the target corrects no checksums, it looks up a fixed picture, which is
    # not in the file. The cache also finds no picture in another owner's file.
    rows = bytes(range(30))
    kept = picture(20, 10, 2, 0, rows)
    write("picture_cache", "another-owner", bytes([0b00000, 1]) + whole_file(kept, FIRST, owner=1))
    write("picture_cache", "cut-short", bytes([0b00111, 0]) + kept[:SECTOR + 26])
    write("picture_cache", "cut-short-in-the-header", bytes([0b00101, 0]) + kept[:90])
    write("picture_cache", "cut-short-in-the-lists", bytes([0b00101, 1]) + whole_file(kept, FIRST)[:700])
    # A picture that would be larger than the longest file.
    write("picture_cache", "larger-than-a-file", bytes([0b00001, 0]) + picture(60000, 60000, 256, 0, rows))
    # 3,000 bytes of rows, which fill the cache's memory several times. The
    # cache gathers them a sector at a time, and three sectors at a time.
    rows = bytes(numbers.randrange(256) for _ in range(50 * 60))
    kept = picture(200, 60, 4, 0, rows)
    write("picture_cache", "many-sectors-one-at-a-time", bytes([0b0001111, 0]) + kept)
    write("picture_cache", "many-sectors-three-at-a-time", bytes([0b1001111, 0]) + kept)
    # The target reads the same rows four at a time, and resumes the read after
    # each call, with the rows' checksum corrected and without.
    write("picture_cache", "many-sectors-resumed", bytes([0b10001111, 0]) + kept)
    write("picture_cache", "many-sectors-resumed-unmended", bytes([0b10001101, 0]) + kept)
    # A list of three pictures of different sizes. The target looks up the
    # newest, the one before it, and the oldest.
    listed = b""
    before = 0
    for height in (10, 12, 14):
        at = FIRST + len(listed)
        listed += picture(20, height, 2, 0, bytes((height * n) % 256 for n in range(3 * height)), before)
        before = at
    for back, name in ((0, "newest"), (1, "second"), (2, "oldest")):
        write("picture_cache", f"list-of-three-{name}", bytes([0b0100011 | (back << 2), newest_at(before - FIRST)]) + listed)
    # A list of two pictures made from one original. The target searches for the
    # picture that fills a box: one fills it in width, and the other in height.
    listed = b""
    before = 0
    for width, height in ((20, 30), (33, 50)):
        at = FIRST + len(listed)
        listed += picture(width, height, 2, 0, bytes((width * n) % 256 for n in range((width + 7) // 8 * height)), before,
                          original=(200, 300))
        before = at
    for back, name in ((0, "in-height"), (1, "in-width")):
        write("picture_cache", f"fills-a-box-{name}", bytes([0b0100011 | (back << 2), newest_at(before - FIRST)]) + listed)
    # An original as large as a header can state.
    write("picture_cache", "largest-original",
          bytes([0b00011, 0]) + picture(20, 20, 2, 0, bytes(range(60)), original=(0xFFFFFFFF, 0xFFFFFFFF)))
    # An original so wide that its height in the box rounds to zero, with a
    # picture of one row, and with a picture without rows, which no search
    # finds.
    for height in (1, 0):
        write("picture_cache", f"flat-original-{height}-high",
              bytes([0b00011, 0]) + picture(300, height, 2, 0, bytes(38 * height), original=(60000, 90)))
    # A list that leads back to its newest picture, and one that leads into the
    # middle of a sector.
    for name, wrong in (("forward", FIRST), ("inside-a-sector", FIRST - 100)):
        rows = bytes(range(39))
        write("picture_cache", f"list-that-leads-{name}", bytes([0b00111, 0]) + picture(20, 13, 2, 0, rows, wrong))
    # An unlisted picture, which no search finds, alone and after a listed copy.
    # Then a picture whose rows' checksum the target leaves wrong, so that the
    # cache unlists it, alone and after a copy whose rows are right.
    rows = bytes(range(39))
    write("picture_cache", "unlisted", bytes([0b00011, 0]) + picture(20, 13, 2, 0, rows, unlisted=True))
    kept = picture(20, 13, 2, 0, rows)
    second = picture(20, 13, 2, 0, rows, before=FIRST, unlisted=True)
    write("picture_cache", "unlisted-after-a-copy", bytes([0b00011, newest_at(len(kept))]) + kept + second)
    damaged = bytearray(kept)
    damaged[SECTOR + 8] ^= 0xFF
    write("picture_cache", "damaged-rows", bytes([0b00001, 0]) + bytes(damaged))
    write("picture_cache", "damaged-rows-resumed", bytes([0b10000001, 0]) + bytes(damaged))
    second = bytearray(picture(20, 13, 2, 0, rows, before=FIRST))
    second[SECTOR + 8] ^= 0xFF
    write("picture_cache", "damaged-rows-after-a-copy", bytes([0b00001, newest_at(len(kept))]) + kept + bytes(second))
    write("picture_cache", "not-a-picture", bytes([0b00001, 1]) + b"<svg/>" * 20)
    # A file of an odd length, so that the picture that the target stores in it
    # has rows of 13 bytes. Written a row at a time, they end a byte short of a
    # sector's end.
    kept = picture(20, 23, 2, 0, bytes((7 * n) % 256 for n in range(69)))
    write("picture_cache", "rows-that-end-a-byte-short-of-a-sector", bytes([0b0000011, 0]) + kept + b"\x00")
    write("picture_cache", "rows-that-end-a-byte-short-of-a-sector-resumed", bytes([0b10000011, 0]) + kept + b"\x00")
