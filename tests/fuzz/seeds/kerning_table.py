"""The seeds of the fuzz target kerning_table
(tests/fuzz/kerning_table_fuzz.cpp).

Its input: a byte that selects a size, eight glyphs, then a kerning image.
"""

import struct
import zlib

from .registry import write


def make() -> None:
    def seed(name: str, enabled: int, starts: tuple[int, int, int]) -> None:
        header = struct.pack("<4sII4HI", b"BNK\x01", 0, 0, 3, 3, 2, 2, 1000)
        members = struct.pack("<6H", 1, 0, 2, 1, 3, 0)
        pairs = struct.pack("<HiHiHi", 0, -15, 1, 70000, 1, 20)
        image = header + bytes([enabled]) * 12 + members * 2 + struct.pack("<III", *starts) + pairs
        text = bytes([24, 3, 2, 1, 2, 4, 3, 5, 6])
        write("kerning_table", name, text + image + struct.pack("<I", zlib.crc32(image)))

    seed("shared-classes", 255, (0, 2, 3))
    seed("over-the-limit", 0, (0, 2, 3))
    seed("short-row", 255, (0, 4, 3))
