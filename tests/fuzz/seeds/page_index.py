"""The seeds of the fuzz target page_index (tests/fuzz/page_index_fuzz.cpp).

Its input: byte 0 (whether the target repairs the checksums, and the place for
which it requests a summary), then the file for the only chapter of a book.
"""

import struct
import zlib

from .registry import declared, write

VERSION = declared("books/include/books/page_index.h", "kPageIndexFormat")


def sector(body: bytes) -> bytes:
    body = body.ljust(508, b"\0")
    return body + struct.pack("<I", zlib.crc32(body))


def make() -> None:
    directory = sector(b"BNPD" + struct.pack("<HHII", VERSION, 0, 1, 1024)) + bytes(512)
    for name, pages, apart in (("dense", 3, 1), ("sparse", 5762, 8)):
        starts = b"".join(struct.pack("<I", i << 14) for i in range(0, pages, apart))
        record = bytearray()
        for part, at in enumerate(range(0, len(starts), 480)):
            header = b"BNPC" + struct.pack("<HHIIIIHH", VERSION, part, 1024, 7, 11, 16000, 0, pages)
            record += sector(header + starts[at:at + 480])
        write("page_index", name, b"\x01" + directory + record)
    write("page_index", "truncated", b"\x00" + directory + record[:-1])

    # Summaries of a count that keeps every eighth start, for a place at a kept
    # start, past one, and past the last one. The chapter has two pages from
    # that last start to its end, or only one.
    def sparse(pages: int) -> bytes:
        starts = b"".join(struct.pack("<I", i << 14) for i in range(0, pages, 8))
        return b"".join(sector(b"BNPC" + struct.pack("<HHIIIIHH", VERSION, part, 1024, 7, 11, 16000, 0, pages)
                               + starts[at:at + 480]) for part, at in enumerate(range(0, len(starts), 480)))

    for name, place, pages in (("a-summary-up-to-a-start", 40, 5762), ("a-summary-between-two-starts", 41, 5762),
                               ("a-summary-past-the-last-start", 127, 5762),
                               ("a-summary-past-the-start-of-the-last-page", 127, 5761)):
        write("page_index", name, bytes([1 | (place << 1)]) + directory + sparse(pages))

    # Two copies of the directory, each of which names its own record. The later
    # number is in the second copy, in the first, or past the point where the
    # numbers wrap around. Then records of another chapter, layout, or length.
    def copy(sequence: int, at: int) -> bytes:
        return sector(b"BNPD" + struct.pack("<HHII", VERSION, 0, sequence, at))

    def count(at: int, pages: int, layout: int = 7, chapter: int = 11, blocks: int = 16000) -> bytes:
        header = b"BNPC" + struct.pack("<HHIIIIHH", VERSION, 0, at, layout, chapter, blocks, 0, pages)
        return sector(header + b"".join(struct.pack("<I", i << 14) for i in range(pages)))

    counts = count(1024, 3) + count(1536, 4)
    for name, first, second in (("the-second-copy-later", 5, 6), ("the-first-copy-later", 6, 5),
                                ("the-second-copy-later-past-the-last-number", 0xFFFFFFFF, 0)):
        write("page_index", name, b"\x01" + copy(first, 1024) + copy(second, 1536) + counts)
    for name, other in (("of-another-layout", {"layout": 8}), ("of-another-chapter", {"chapter": 12}),
                        ("of-a-chapter-of-another-length", {"blocks": 15999})):
        write("page_index", name, b"\x01" + copy(1, 1024) + bytes(512) + count(1024, 3, **other))
    # The second page begins where the chapter ends.
    header = b"BNPC" + struct.pack("<HHIIIIHH", VERSION, 0, 1024, 7, 11, 16000, 0, 2)
    write("page_index", "a-page-that-begins-at-the-chapter-s-end",
          b"\x01" + directory + sector(header + struct.pack("<II", 0, 16000 << 14)))
