"""The seeds of the fuzz target glyph_store (tests/fuzz/glyph_store_fuzz.cpp).

Its input: byte 0 (the shape of a group, the number of groups, and what the
flash holds at the start), with bit 4 a length and that many bytes for every
group, then requests of four bytes.
"""

from __future__ import annotations

import random
import struct

from .registry import write

PUT, PUT_TOO, FIND, FIND_TOO, ERASE, CUT, RESTART, PUT_IN_PARTS = range(8)


def make() -> None:

    def requests(items: list[tuple[int, int, int]]) -> bytes:
        return b"".join(bytes([what, which]) + struct.pack("<H", number) for what, which, number in items)

    def seed(name: str, shape: int, groups: int, items: list[tuple[int, int, int]], held: bytes | None = None,
             header: bool = False) -> None:
        first = shape | (groups << 2) | (0x10 if held is not None else 0) | (0x20 if header else 0)
        start = b"" if held is None else struct.pack("<H", len(held)) + held
        write("glyph_store", name, bytes([first]) + start + requests(items))

    chooser = random.Random(23)

    def some(kinds: list[int], count: int, keys: int, longest: int) -> list[tuple[int, int, int]]:
        made = []
        for _ in range(count):
            what = chooser.choice(kinds)
            which = chooser.randrange(keys)
            number = chooser.randrange(longest)
            made.append((what, which, number))
        return made

    # Values that the store stores and finds, as it does while someone reads.
    seed("stored-and-found", 3, 1, some([PUT, PUT, FIND, PUT_IN_PARTS], 120, 200, 300))
    # Small groups that fill up, and groups that the store erases.
    seed("groups-that-fill", 0, 2, some([PUT, PUT, PUT, FIND, ERASE], 200, 256, 500))
    seed("few-slots", 2, 1, some([PUT, PUT, FIND, ERASE], 120, 256, 60))
    seed("one-group", 1, 0, some([PUT, PUT, FIND, ERASE, RESTART], 150, 256, 400))
    # The power fails during writes, after any number of bytes, and leaves the
    # byte that was being written in any state.
    cuts = []
    for at in range(0, 120, 3):
        cuts += [(CUT, 0, at | (chooser.randrange(256) << 8)), (PUT, at, 80), (FIND, at, 0), (PUT, at, 80)]
    seed("power-lost-in-a-write", 1, 1, cuts)
    seed("power-lost-and-restarts", 0, 3, some([PUT, PUT, CUT, FIND, RESTART, ERASE], 250, 64, 300))
    # Values longer than one write, a value as long as a group can hold, and a
    # value that is too long for a group.
    seed("long-values", 3, 1, [(PUT, 1, 0x8000 | 16265), (PUT, 2, 0x8000 | 16000), (FIND, 1, 0), (PUT, 3, 0x8000 | 16300),
                               (PUT, 7, 0), (PUT_IN_PARTS, 200, 599), (FIND, 200, 0), (ERASE, 0, 0), (ERASE, 0, 1)])
    # Values that consist mostly of the byte of erased flash, which a record may
    # contain and end in. The power also fails while the store writes them.
    seed("values-of-erased-bytes", 1, 1, some([PUT, FIND, CUT, RESTART], 160, 64, 200) + [(PUT, 3 + 4 * i, 300) for i in range(20)])

    # The keys from 224 on are pairs of keys with the same tag, the same group,
    # and the same first slot. The store must not confuse the two keys of a
    # pair, before and after it has stored both.
    twins = []
    for pair in range(16):
        one, other = 224 + 2 * pair, 225 + 2 * pair
        twins += [(PUT, one, 20 + pair), (FIND, other, 0), (PUT, other, 90 - pair), (FIND, one, 0), (FIND, other, 0)]
    seed("keys-with-one-tag", 1, 1, twins + [(RESTART, 0, 0)] + [(FIND, which, 0) for which in range(224, 256)])
    seed("keys-with-one-tag-in-few-slots", 2, 2,
         [(what, 224 + which % 32, number) for what, which, number in some([PUT, PUT, FIND, ERASE, CUT], 200, 32, 120)])

    # Flash that holds meaningless bytes in every group.
    noise = bytes(chooser.randrange(256) for _ in range(900))
    seed("flash-that-holds-anything", 1, 2, some([PUT, FIND, FIND, ERASE], 150, 256, 200), held=noise)
    # Groups with valid headers, and with meaningless slots and records. Some of
    # the slots are whole (each half is the other's complement) and point
    # anywhere.
    slots = b""
    for _ in range(40):
        half = bytes(chooser.randrange(256) for _ in range(4))
        slots += chooser.choice([half + bytes(255 - b for b in half), b"\xff" * 8, half + half])
    seed("slots-that-lead-anywhere", 1, 1, some([PUT, FIND, FIND, ERASE], 200, 256, 200),
         held=slots + bytes(chooser.randrange(256) for _ in range(600)), header=True)
    # A record that claims more bytes than its group has left.
    record = struct.pack("<IIHHH", 1, 5, 30, 1, 0xFFFF) + b"\x00" * 40
    key_slots = b"".join(struct.pack("<HH", tag, 84) + struct.pack("<HH", 0xFFFF - tag, 0xFFFF - 84) for tag in range(40))
    seed("a-record-longer-than-its-group", 1, 0, [(FIND, which, 0) for which in range(0, 256, 3)] + [(PUT, 21, 50)],
         held=key_slots + record, header=True)
