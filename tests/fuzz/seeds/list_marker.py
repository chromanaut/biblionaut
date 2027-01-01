"""The seeds of the fuzz target list_marker (tests/fuzz/list_marker_fuzz.cpp).

Its input: the marker, the item's number, a shape, its box, and the extra room
for the bitmap.
"""

from __future__ import annotations

import struct

from .registry import write


def make() -> None:

    def seed(name: str, marker: int, number: int, shape: int = 0, width: int = 0, height: int = 0,
             more: int = 0) -> None:
        write("list_marker", name, bytes([marker]) + struct.pack("<I", number) +
              bytes([shape, width, height]) + struct.pack("<b", more))

    seed("a-disc", 1, 1, 0, 9, 9)
    seed("a-circle", 2, 3, 1, 10, 10)
    seed("a-square", 3, 7, 2, 7, 7)
    seed("figures", 4, 1250, 0, 6, 6)
    seed("the-largest-number", 4, 0xFFFFFFFF)
    seed("a-leading-zero", 5, 7, 1, 3, 3)
    seed("letters-past-z", 6, 703, 1, 1, 1)
    seed("letters-of-the-largest-number", 7, 0xFFFFFFFF)
    seed("no-letter-for-nothing", 6, 0)
    seed("the-longest-roman-numerals", 8, 3888, 1, 255, 255)
    seed("past-roman-numerals", 9, 4000, 0, 255, 1)
    seed("no-roman-numeral-for-nothing", 9, 0, 1, 4, 9)
    seed("none", 0, 5, 0, 0, 5)
    seed("no-such-marker", 200, 5, 2, 5, 0)
    seed("a-byte-short-of-room", 1, 1, 0, 9, 9, -1)
    seed("room-to-spare", 2, 1, 1, 9, 9, 100)
    write("list_marker", "nothing", b"")
