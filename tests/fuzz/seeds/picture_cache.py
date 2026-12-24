"""The seeds of the fuzz target picture_cache (tests/fuzz/picture_cache_fuzz.cpp).

Its input: byte 0 (which checksums the target corrects, how many rows per call, how much memory,
whether reads resume), then a file of the cache.
"""

from __future__ import annotations

import random
import struct
import zlib

from .registry import write


def picture_cache_file(width: int, height: int, levels: int, turn: int, rows: bytes, unlisted: bool = False) -> bytes:
    """A file as the cache writes it: the header's sector, then the rows."""
    header = bytearray(512)
    header[0:4] = b"BNPC"
    struct.pack_into("<HHHHBB", header, 4, 4, levels, width, height, turn, 1 if unlisted else 0)
    struct.pack_into("<QIIII", header, 16, 0x0123456789ABCDEF, 4096, 77, zlib.crc32(rows), 5)
    struct.pack_into("<I", header, 40, zlib.crc32(bytes(header[:40])))
    return bytes(header) + rows


def make() -> None:
    numbers = random.Random(64)
    for name, width, height, levels in (("two-levels", 20, 10, 2), ("four-levels", 13, 7, 4),
                                        ("sixteen-levels", 9, 4, 16), ("gray", 5, 3, 256), ("one-row", 300, 1, 2)):
        bits = 1 if levels <= 2 else 2 if levels <= 4 else 4 if levels <= 16 else 8
        row_bytes = (width * bits + 7) // 8
        rows = bytes(numbers.randrange(256) for _ in range(row_bytes * height))
        file = picture_cache_file(width, height, levels, 1, rows)
        write("picture_cache", name, bytes([0b00011]) + file)
        write("picture_cache", name + "-unmended", bytes([0b10100]) + file)
    rows = bytes(range(60))
    write("picture_cache", "cut-short", bytes([0b00111]) + picture_cache_file(20, 10, 2, 0, rows)[:512 + 26])
    write("picture_cache", "cut-short-in-the-header", bytes([0b00101]) + picture_cache_file(20, 10, 2, 0, rows)[:90])
    # Rows that fill the cache's memory several times over: 3,000 bytes of
    # them, gathered a sector at a time and three sectors at a time.
    rows = bytes(numbers.randrange(256) for _ in range(50 * 60))
    file = picture_cache_file(200, 60, 4, 0, rows)
    write("picture_cache", "many-sectors-one-at-a-time", bytes([0b0001111]) + file)
    write("picture_cache", "many-sectors-three-at-a-time", bytes([0b1011011]) + file)
    # The same rows read two at a time, resuming the read after each call,
    # once with the rows' checksum corrected and once without.
    write("picture_cache", "many-sectors-resumed", bytes([0b10000111]) + file)
    write("picture_cache", "many-sectors-resumed-unmended", bytes([0b10000101]) + file)
    # A picture that no search finds; and one whose rows' checksum the target
    # leaves wrong, so that the cache unlists it.
    rows = bytes(range(39))
    write("picture_cache", "unlisted", bytes([0b00011]) + picture_cache_file(20, 13, 2, 0, rows, unlisted=True))
    file = picture_cache_file(20, 13, 2, 0, rows)
    write("picture_cache", "damaged-rows", bytes([0b00001]) + file[:520] + b"\xff" + file[521:])
    write("picture_cache", "damaged-rows-resumed", bytes([0b10000101]) + file[:520] + b"\xff" + file[521:])
    write("picture_cache", "not-a-picture", bytes([0b00001]) + b"<svg/>" * 20)
    # A file of an odd length, so that the picture that the target stores
    # beside it has rows of 13 bytes, and of a length that gives that
    # picture 348 rows: written a row at a time to a cache with one sector of
    # memory, the rows end one byte short of a sector's end.
    write("picture_cache", "rows-that-end-a-byte-short-of-a-sector",
          bytes([0b0000011]) + picture_cache_file(20, 23, 2, 0, bytes((7 * n) % 256 for n in range(69))))
    write("picture_cache", "rows-that-end-a-byte-short-of-a-sector-resumed",
          bytes([0b10000011]) + picture_cache_file(20, 23, 2, 0, bytes((7 * n) % 256 for n in range(69))))
