"""The seeds of the fuzz target face_plan (tests/fuzz/face_plan_fuzz.cpp).

Its input: a character to look up (four bytes), then a face plan with a small
kerning image.
"""

import struct
import zlib

from .registry import write


def make() -> None:
    def checked(data: bytes) -> bytes:
        return data + struct.pack("<I", zlib.crc32(data))

    def seed(name: str, query: int, codes: tuple[int, ...], numbers: tuple[int, ...], joins: bytes) -> None:
        font = zlib.crc32(b"F")
        glyphs = struct.pack(f"<{len(numbers)}I", *numbers)
        header = struct.pack("<4s4I", b"BNP\x01", font, len(codes), len(numbers), len(joins) // 8)
        kern = struct.pack("<4sII4HI", b"BNK\x01", font, zlib.crc32(glyphs), 0, 0, 0, 0, 1000)
        kerning = checked(kern + bytes([255]) * 12 + bytes(4))
        plan = header + struct.pack(f"<{len(codes)}I", *codes) + glyphs + joins + kerning
        write("face_plan", name, struct.pack("<I", query) + checked(plan))

    seed("missing", 65, (), (0,), b"")
    seed("aliases", 160, (32, 160), (0, 3, 3), b"")
    seed("ligatures", 102, (102, 105), (0, 17, 19, 30, 31), struct.pack("<8H", 1, 1, 2, 3, 1, 1, 0, 4))
    seed("unordered", 106, (106, 105), (0, 17, 19), b"")
    ascii = (0, 13, *range(32, 127), 160)
    seed("ascii", 65, ascii, tuple(range(len(ascii) + 1)), b"")
