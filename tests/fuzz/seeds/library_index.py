"""The seeds of the fuzz target library_index (tests/fuzz/library_index_fuzz.cpp).

Its input: byte 0 (whether the target repairs the records, and which book is open), how much of
the open book had been read, then the file.
"""

from __future__ import annotations

import struct
import zlib

from .registry import declared, TEXT, write


# The version of the index's format that a seed must carry for the code to read it.
LIBRARY_FORMAT = declared("reader/include/reader/library_index.h", "kLibraryFormat")

# Byte 0: 1 repairs every record; the open book is none, another one, or the
# one of the first or the last record; and its share is exact.
REPAIR = 1
OPEN_ANOTHER, OPEN_FIRST, OPEN_LAST = 2, 4, 6
EXACT = 8


def record(name: str, title: str, author: str, percent: int, read: int, exact: int = 1) -> bytes:
    """A record of the index, whole."""
    texts = [text.encode() for text in (name, title, author)]
    head = b"BNLB" + struct.pack("<HBBIBBBB", LIBRARY_FORMAT, percent, exact, read, *map(len, texts), 0)
    body = head + b"".join(text.ljust(room, b"\0") for text, room in zip(texts, (248, 120, 64)))
    body += bytes(508 - len(body))
    return body + struct.pack("<I", zlib.crc32(body))


def make() -> None:

    def seed(name: str, choices: int, percent: int, file: bytes) -> None:
        write("library_index", name, bytes([choices, percent]) + file)

    whale = record("whale.epub", "Moby-Dick", "Herman Melville", 42, 7)
    emma = record("Emma.epub", "Emma", "Jane Austen", 100, 8)
    unknown = record("walden.epub", "Walden", "", 255, 3, exact=0)
    seed("no-book-open", 0, 0, whale + emma + unknown)
    seed("the-first-book-open", OPEN_FIRST | EXACT, 43, whale + emma + unknown)
    seed("the-last-book-open-at-a-share-not-known", OPEN_LAST, 200, unknown + whale)
    seed("a-new-book", OPEN_ANOTHER, 1, whale + emma)
    seed("a-new-book-over-a-spoiled-record", OPEN_ANOTHER, 1, whale[:60] + b"\x99" + whale[61:] + emma)
    seed("two-records-of-one-book", OPEN_FIRST, 5, whale + record("WHALE.epub", "Another", "Other", 9, 9))
    seed("a-step-and-one-more", OPEN_LAST, 5,
         b"".join(record(f"{at}.epub", f"Title {at}", "Author", at, at) for at in range(9)))
    seed("the-last-number-there-is", OPEN_FIRST, 5, record("a.epub", "A", "B", 1, 0xFFFFFFFF))
    seed("spoiled-and-repaired", REPAIR | OPEN_FIRST, 5, whale[:20] + b"\x99" + whale[21:] + emma)
    seed("another-version", OPEN_FIRST, 5, whale[:4] + struct.pack("<H", LIBRARY_FORMAT + 1) + whale[6:])
    seed("a-record-cut-short", OPEN_ANOTHER, 5, whale + emma[:200])
    seed("nothing", OPEN_ANOTHER, 5, b"")
    seed("text", REPAIR | OPEN_FIRST, 5, TEXT.encode()[:1024])
