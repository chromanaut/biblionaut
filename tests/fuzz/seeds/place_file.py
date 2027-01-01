"""The seeds of the fuzz target place_file (tests/fuzz/place_file_fuzz.cpp).

Its input: byte 0 (which slots the target repairs, and what the search for the
place's source finds), the number of the chapter's blocks, the block found,
where that block began, then the file.
"""

from __future__ import annotations

import struct
import zlib

from .registry import declared, TEXT, write


# The version of a place file's format that a seed must carry for the code to read it.
PLACE_FORMAT = declared("epub/include/epub/place_file.h", "kPlaceFormat")


def place_slot(sequence: int, chapter: int, block: int, into: int, source: int, rules: int = 3) -> bytes:
    """Returns a whole slot of a place file."""
    head = b"BNPL" + struct.pack("<HHIIIIIIII", PLACE_FORMAT, rules, sequence, 81234, 0x5A2B1C3D, 0xCAFEF00D, chapter,
                                 block, into, source)
    body = head + bytes(508 - len(head))
    return body + struct.pack("<I", zlib.crc32(body))


def make() -> None:

    # Byte 0: 1 repairs the first slot, and 2 the second. 4 makes the block that
    # the search finds begin where the place records, and 8 makes the search
    # find nothing.
    def seed(name: str, choices: int, file: bytes, blocks: int = 40, found: int = 9, source: int = 1000) -> None:
        write("place_file", name, bytes([choices]) + struct.pack("<HHH", blocks, found, source) + file)

    first = place_slot(6, 2, 9, 0, 1000)
    second = place_slot(7, 2, 12, 31, 1300)
    seed("two-slots-the-second-newer", 0, first + second)
    seed("two-slots-the-first-newer", 0, place_slot(8, 0, 3, 0, 400) + second)
    seed("one-slot", 0, first)
    seed("one-slot-found-by-its-source", 4, first)
    seed("one-slot-and-its-source-not-found", 8, first, blocks=0)
    seed("a-place-past-the-chapters-blocks", 4, place_slot(1, 0, 900, 12, 77), blocks=5, found=4)
    seed("the-second-slot-spoiled", 0, first + second[:100] + b"\x55" + second[101:])
    seed("both-slots-spoiled-and-mended", 3, first[:40] + b"\x99" + first[41:] + second[:40] + b"\x99" + second[41:])
    seed("the-last-number-there-is-and-the-first", 0, place_slot(0xFFFFFFFF, 1, 1, 1, 100) + place_slot(0, 1, 2, 0, 200))
    seed("numbers-half-round-apart", 0, place_slot(5, 1, 1, 1, 100) + place_slot(0x80000005, 1, 2, 0, 200))
    seed("another-version", 0, first[:4] + struct.pack("<H", PLACE_FORMAT + 1) + first[6:])
    seed("a-file-cut-short", 0, first[:300])
    seed("a-file-longer-than-two-slots", 0, first + second + TEXT.encode()[:400])
    seed("nothing", 0, b"")
    seed("text", 3, TEXT.encode()[:1024])
