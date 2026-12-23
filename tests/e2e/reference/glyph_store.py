"""A second reader of a glyph store's flash (draw/glyph_store.h), written from the layout.

It shares none of the code that the firmware finds a glyph with. It finds a
key's value by the layout alone: the key's group by its CRC-32, the slot at
which the search begins and the tag by one more byte of the same CRC, and
then the slots in turn until an erased one.
"""

from __future__ import annotations

import struct
import zlib

SECTOR = 4096
HEADER = 16
SLOT = 8
MOST_PROBES = 32
MOST_GROUPS = 128
ERASED_SLOT = b"\xff" * SLOT


def whole(piece: bytes) -> bool:
    """Whether the second half of `piece` is the complement of the first."""
    half = len(piece) // 2
    return all(piece[half + i] == 255 - piece[i] for i in range(half))


class Store:
    """The flash of a store whose groups have `sectors` sectors and `slots` slots."""

    def __init__(self, flash: bytes, sectors: int = 8, slots: int = 508) -> None:
        self.flash = flash
        self.group_bytes = sectors * SECTOR
        self.slots = slots
        self.groups = min(len(flash) // self.group_bytes, MOST_GROUPS)
        self.table_end = HEADER + slots * SLOT
        self.header = b"BNGS" + bytes([2, sectors]) + struct.pack("<H", slots)

    def group(self, number: int) -> bytes:
        return self.flash[number * self.group_bytes:(number + 1) * self.group_bytes]

    def is_open(self, number: int) -> bool:
        head = self.group(number)[:HEADER]
        return head[:8] == self.header and whole(head)

    def record(self, group: bytes, slot: int) -> tuple[bytes, bytes] | None:
        """The key and the value of the record that `slot` of `group` leads to, if both are whole."""
        entry = group[HEADER + slot * SLOT:HEADER + (slot + 1) * SLOT]
        if not whole(entry):
            return None
        at = struct.unpack_from("<H", entry, 2)[0] * 4
        if at < self.table_end or at + 14 > len(group):
            return None
        length = struct.unpack_from("<H", group, at + 12)[0]
        tail = at + 14 + length
        if not 1 <= length <= 16265 or tail + 5 > len(group) or group[tail + 4] != 0:
            return None
        if struct.unpack_from("<I", group, tail)[0] != zlib.crc32(group[at:tail]):
            return None
        return group[at:at + 12], group[at + 14:tail]

    def find(self, font: int, glyph: int, size: int, rules: int) -> tuple[bytes, int, int] | None:
        """The value of a key, the group it is in and the slots examined; None if the store has none."""
        key = struct.pack("<IIHH", font, glyph, size, rules)
        checksum = zlib.crc32(key)
        mixed = zlib.crc32(b"\x5a", checksum)
        own = checksum % self.groups
        examined = 0
        for number in dict.fromkeys((own, (own + 1) % self.groups)):
            if not self.is_open(number):
                continue
            group = self.group(number)
            slot = (mixed >> 16) % self.slots
            for _ in range(min(MOST_PROBES, self.slots)):
                examined += 1
                entry = group[HEADER + slot * SLOT:HEADER + (slot + 1) * SLOT]
                if entry == ERASED_SLOT:
                    break
                if struct.unpack_from("<H", entry, 0)[0] == mixed & 0xFFFF:
                    found = self.record(group, slot)
                    if found is not None and found[0] == key:
                        return found[1], number, examined
                slot = (slot + 1) % self.slots
        return None

    def values(self) -> list[tuple[int, bytes, bytes]]:
        """Every whole record that a slot of an open group leads to: its group, its key and its value."""
        held = []
        for number in range(self.groups):
            if self.is_open(number):
                group = self.group(number)
                for slot in range(self.slots):
                    found = self.record(group, slot)
                    if found is not None:
                        held.append((number, found[0], found[1]))
        return held

    def records_end(self, number: int) -> int:
        """Where the records of an open group end: after its last byte that is not erased, at a multiple of four."""
        group = self.group(number)
        written = len(group.rstrip(b"\xff"))
        return (max(written, self.table_end) + 3) // 4 * 4
