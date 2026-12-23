"""The seeds of the fuzz target region_heap (tests/fuzz/region_heap_fuzz.cpp).

Its input: byte 0 (the block), then requests of three bytes.
"""

from __future__ import annotations

import random
import struct

from .registry import write


def make() -> None:

    def seed(name: str, block: int, offset: int, requests: list[tuple[int, int]]) -> None:
        body = b"".join(bytes([what]) + struct.pack("<H", number) for what, number in requests)
        write("region_heap", name, bytes([block | (offset << 3)]) + body)

    chooser = random.Random(11)

    def some(kinds: list[int], count: int) -> list[tuple[int, int]]:
        return [(chooser.choice(kinds), chooser.randrange(65536)) for _ in range(count)]

    # A piece freed twice, where its old record still reads "in use": the
    # requests allocate two pieces and free them in that order, so that the
    # second merges with the free space that the first left, and its record
    # remains inside that space. Then request 4 frees the second again,
    # with a number that selects the second of the freed pieces. A heap
    # that trusted the bytes at that address would accept the second free.
    seed("a-piece-given-back-twice", 0, 0, [(0, 32), (0, 32), (2, 0), (2, 0), (4, 4), (0, 48), (0, 16), (5, 4)])

    # As a parser uses it: mostly allocating, some resizing, some freeing.
    seed("as-a-parser-would", 0, 0, some([0, 0, 0, 1, 2, 3, 3, 7], 80))
    seed("with-mistakes", 1, 0, some([0, 0, 1, 2, 2, 3, 4, 4, 5], 80))
    seed("a-block-that-starts-anywhere", 2, 3, some([0, 1, 2, 3, 4, 5, 7], 40))
    seed("a-small-block", 3, 0, some([0, 2, 3, 4, 7], 30))
    seed("blocks-too-small-to-use", 6, 1, some([0, 2, 4, 5, 7], 12))
    seed("no-block", 7, 0, some([0, 2, 4], 6))
    seed("everything-taken-back", 0, 0, some([0, 0, 1, 2], 20) + [(6, 0)] + some([0, 3, 4, 5], 20))
    seed("the-largest-block", 4, 0, some([0, 0, 1, 3], 60))

    # Records that something overwrites. In the first, the request with byte
    # 14 writes text over the size of the second of three pieces, and then the
    # target makes the first piece larger, frees it, and allocates again. In the
    # second, the request writes 8 over the third piece's record of the size of
    # the piece before it, a piece that the target has freed, and then the target
    # frees the third.
    seed("a-size-overwritten", 1, 0,
         [(0, 40), (0, 40), (0, 40), (14, 1 + 3 * (0x61 << 4 | 2 << 2)), (3, 0x0064), (2, 0), (0, 40), (0, 40)])
    seed("a-size-of-the-piece-before-overwritten", 1, 0,
         [(0, 40), (0, 40), (0, 40), (2, 1), (14, 1 + 2 * (1 << 4 | 1)), (2, 1), (0, 100), (0, 40)])
    seed("with-overwritten-records", 0, 0, some([0, 0, 0, 1, 2, 3, 3, 4, 14], 80) + [(6, 0)] + some([0, 2, 3, 14], 40))
