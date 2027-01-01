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

    # A piece freed twice, whose old record still reads "in use". The requests
    # allocate two pieces and free them in the same order. The second then
    # merges with the free space of the first, and its record remains inside
    # that space. Request 4 frees the second again, because its number selects
    # the second of the freed pieces. A heap that trusted the bytes at that
    # address would accept this.
    seed("a-piece-given-back-twice", 0, 0, [(0, 32), (0, 32), (2, 0), (2, 0), (4, 4), (0, 48), (0, 16), (5, 4)])

    # As a parser uses a heap: mostly allocations, some resizes, and some frees.
    seed("as-a-parser-would", 0, 0, some([0, 0, 0, 1, 2, 3, 3, 7], 80))
    seed("with-mistakes", 1, 0, some([0, 0, 1, 2, 2, 3, 4, 4, 5], 80))
    seed("a-block-that-starts-anywhere", 2, 3, some([0, 1, 2, 3, 4, 5, 7], 40))
    seed("a-small-block", 3, 0, some([0, 2, 3, 4, 7], 30))
    seed("blocks-too-small-to-use", 6, 1, some([0, 2, 4, 5, 7], 12))
    seed("no-block", 7, 0, some([0, 2, 4], 6))
    seed("everything-taken-back", 0, 0, some([0, 0, 1, 2], 20) + [(6, 0)] + some([0, 3, 4, 5], 20))
    seed("the-largest-block", 4, 0, some([0, 0, 1, 3], 60))

    # Records that something overwrites. In the first seed, the request with
    # byte 14 writes text over the size of the second of three pieces. The
    # target then makes the first piece larger, frees it, and allocates again.
    # In the second seed, the target frees the second of three pieces. The
    # request then writes 8 over that piece's size in the record of the third,
    # and the target frees the third.
    seed("a-size-overwritten", 1, 0,
         [(0, 40), (0, 40), (0, 40), (14, 1 + 3 * (0x61 << 4 | 2 << 2)), (3, 0x0064), (2, 0), (0, 40), (0, 40)])
    seed("a-size-of-the-piece-before-overwritten", 1, 0,
         [(0, 40), (0, 40), (0, 40), (2, 1), (14, 1 + 2 * (1 << 4 | 1)), (2, 1), (0, 100), (0, 40)])
    seed("with-overwritten-records", 0, 0, some([0, 0, 0, 1, 2, 3, 3, 4, 14], 80) + [(6, 0)] + some([0, 2, 3, 14], 40))
