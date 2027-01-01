"""The seeds of the fuzz target library_index
(tests/fuzz/library_index_fuzz.cpp).

Its input: byte 0 (whether the target repairs the records, which book is open,
and what the target does first), byte 1 (how much of the open book had been
read), byte 2 (which EPUBs the listing has), then the file.
"""

from __future__ import annotations

import struct
import zlib

from .registry import declared, TEXT, write


# The version of the index's format that a seed must carry for the code to read it.
LIBRARY_FORMAT = declared("books/include/books/library_index.h", "kLibraryFormat")
# The version of the rules that look for a book's cover.
COVER_RULES = declared("epub/include/epub/package.h", "kCoverRules")

# Byte 0: repair every record. The open book is none, another one, or the book
# of the first or the last record. Its percentage is exact. The target adds
# books before it saves the open one. The other bits are how many steps the
# index first reads for another page.
REPAIR = 1
OPEN_ANOTHER, OPEN_FIRST, OPEN_LAST = 2, 4, 6
EXACT = 8
ADD_FIRST = 16
STEP_FIRST = 32

# Byte 2: the listed EPUB of the first or of the last record's book has another
# time, or another size. The open book's bundle records another time, or was
# built from another EPUB.
FIRST_TIME, FIRST_SIZE = 1, 2
LAST_TIME, LAST_SIZE = 4, 8
BUNDLE_TIME = 16
BUNDLE_SIZE = 32


# Kinds of picture file, as a bundle records them (epub::MediaType).
JPEG, SVG = 4, 7


def record(name: str, title: str, author: str, percent: int, read: int, exact: int = 1,
           epub: tuple[int, int] = (300_000, 0x5B214C00), cover: bytes = b"", rules: int = COVER_RULES) -> bytes:
    """Returns a whole record of the index."""
    texts = [text.encode() for text in (name, title, author)]
    head = b"BNLB" + struct.pack("<HBBIBBBB", LIBRARY_FORMAT, percent, exact, read, *map(len, texts), rules)
    body = head + b"".join(text.ljust(room, b"\0") for text, room in zip(texts, (248, 120, 64)))
    body += struct.pack("<II", *epub) + cover
    body += bytes(508 - len(body))
    return body + struct.pack("<I", zlib.crc32(body))


def cover_of(kind: int, number: int, pictures: int, flags: int = 6) -> bytes:
    """Returns the bytes of a record that state where the cover is: a bundle's
    record of a picture, and the fields after it."""
    return struct.pack("<IIIIHHHBBHHI", 70, 9_000, 10_000, 0x1234ABCD, 8, 0, 15, kind, flags, number, pictures, 0xCAFE0123)


def make() -> None:

    def seed(name: str, choices: int, percent: int, file: bytes, epubs: int = 0) -> None:
        write("library_index", name, bytes([choices, percent, epubs]) + file)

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
    never = record("never.epub", "Never Opened", "Nobody", 255, 0, exact=0)
    seed("a-book-never-opened", 0, 0, whale + never)
    covered = record("cover.epub", "Covered", "Nobody", 255, 0, exact=0, cover=cover_of(JPEG, 2, 3))
    seed("a-book-never-opened-with-a-cover", 0, 0, covered + never)
    seed("a-cover-of-a-replaced-epub", 0, 0, covered + whale, FIRST_TIME)
    seed("covers-that-no-row-shows", 0, 0,
         record("svg.epub", "Drawn", "", 255, 0, cover=cover_of(SVG, 0, 1))
         + record("past.epub", "Past the Last", "", 255, 0, cover=cover_of(JPEG, 3, 3)))
    seed("covers-looked-for-under-other-rules", 0, 0,
         record("never.epub", "Never Opened", "Nobody", 255, 0, exact=0, rules=COVER_RULES - 1)
         + record("cover.epub", "Covered", "Nobody", 255, 0, exact=0, cover=cover_of(JPEG, 2, 3), rules=COVER_RULES + 1))
    seed("a-book-that-was-read-to-look-for-the-cover-of", OPEN_ANOTHER, 1,
         record("whale.epub", "Moby-Dick", "Herman Melville", 42, 7, rules=COVER_RULES - 1) + emma)
    seed("a-book-opened-for-the-first-time", OPEN_LAST | ADD_FIRST, 1, whale + never)
    seed("two-places-free-and-two-books-to-write", OPEN_ANOTHER | ADD_FIRST, 1, bytes(512) + whale + bytes(512))
    seed("a-page-before-the-pass-has-ended", STEP_FIRST, 0,
         b"".join(record(f"{at}.epub", f"Title {at}", "Author", at, at) for at in range(15)))
    seed("two-epubs-replaced", 0, 0, whale + emma, FIRST_SIZE | LAST_TIME)
    seed("a-replaced-epub-beside-the-open-book", OPEN_FIRST | ADD_FIRST, 43, whale + emma, LAST_SIZE | BUNDLE_TIME)
    seed("the-open-books-epub-replaced-at-a-share-not-known", OPEN_FIRST, 200, whale + emma, FIRST_SIZE)
    seed("the-open-books-bundle-of-another-epub", OPEN_LAST, 200, whale + emma, FIRST_TIME | BUNDLE_SIZE)
    seed("nothing", OPEN_ANOTHER, 5, b"")
    seed("text", REPAIR | OPEN_FIRST, 5, TEXT.encode()[:1024])
