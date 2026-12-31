"""The seeds of the fuzz target settings_file (tests/fuzz/settings_file_fuzz.cpp).

Its input: byte 0 (which slots the target repairs), then the file.
"""

from __future__ import annotations

import struct
import zlib

from .registry import declared, write


# The version of the settings' format that a seed must carry for the code to read it.
SETTINGS_FORMAT = declared("settings/include/settings/settings_file.h", "kSettingsFormat")


def settings_slot(sequence: int, pixels: int, kind: int, justification: int, book: bytes,
                  length: int | None = None, sleep: int = 0, light: int = 0, vibration: int = 0,
                  warmth: int = 0, switch: int = 0) -> bytes:
    """A slot of the reader's settings file, whole. `light` is the byte that
    holds the light: its position plus one, or 0 for none. `vibration` is the
    byte that holds the vibration: 1 off, 2 on, or 0 for none. `warmth` is the
    byte that holds the light's warmth: the warmth plus one, or 0 for none.
    `switch` is the byte that holds the light's switch: 1 off, 2 on, or 0 for
    none."""
    head = b"BNST" + struct.pack("<HHIBBBBH", SETTINGS_FORMAT, 0, sequence, 0, kind, justification, sleep,
                                 len(book) if length is None else length) + book
    head = head + bytes(273 - len(head)) + bytes([light, vibration, warmth, 0, 0, switch])
    head = head.ljust(326, b"\0") + struct.pack("<HH", pixels, 217 if pixels else 0)
    body = head + bytes(508 - len(head))
    return body + struct.pack("<I", zlib.crc32(body))


def make() -> None:

    # Byte 0: 1 repairs the first slot and 2 the second.
    def seed(name: str, choices: int, file: bytes) -> None:
        write("settings_file", name, bytes([choices]) + file)

    first = settings_slot(6, 29, 0, 0, b"/books/a.epub")
    second = settings_slot(7, 31, 1, 2, b"/books/a-book-with-a-longer-name.epub")
    seed("two-slots-the-second-newer", 0, first + second)
    seed("two-slots-the-first-newer", 0, settings_slot(8, 0, 1, 1, b"/books/b.epub") + second)
    seed("one-slot", 0, first)
    seed("no-book", 0, settings_slot(1, 3, 0, 1, b""))
    seed("the-longest-path", 0, settings_slot(1, 0, 0, 0, b"/books/" + b"n" * 243 + b".epub"))
    seed("a-path-said-to-be-too-long", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", length=256))
    seed("an-unknown-typeface-and-alignment", 0, settings_slot(1, 0, 9, 9, b"/books/a.epub"))
    seed("each-sleep-screen", 0, settings_slot(1, 0, 0, 0, b"/a", sleep=1) + settings_slot(2, 0, 0, 0, b"/a", sleep=2))
    seed("an-unknown-sleep-screen", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", sleep=7))
    seed("the-light-at-each-end", 0,
         settings_slot(1, 0, 0, 0, b"/a", light=1) + settings_slot(2, 0, 0, 0, b"/a", light=101))
    seed("a-light-past-its-most", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", light=102))
    seed("the-vibration-off-and-on", 0,
         settings_slot(1, 0, 0, 0, b"/a", vibration=1) + settings_slot(2, 0, 0, 0, b"/a", vibration=2))
    seed("an-unknown-vibration", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", vibration=3))
    seed("the-warmth-at-each-end", 0,
         settings_slot(1, 0, 0, 0, b"/a", warmth=1) + settings_slot(2, 0, 0, 0, b"/a", warmth=101))
    seed("a-warmth-past-its-most", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", warmth=102))
    seed("the-light-switched-off-and-on", 0,
         settings_slot(1, 0, 0, 0, b"/a", light=41, switch=1) + settings_slot(2, 0, 0, 0, b"/a", light=41, switch=2))
    seed("an-unknown-light-switch", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", light=41, switch=3))
    seed("the-sequence-numbers-wrapping", 0, settings_slot(0xFFFFFFFF, 0, 0, 0, b"/a") + settings_slot(0, 1, 1, 1, b"/b"))
    seed("a-file-cut-short", 0, first + second[:300])
    seed("other-bytes-repaired", 3, bytes(range(256)) * 4)
    seed("a-place-file", 0, b"BNPL" + bytes(508) + bytes(512))
