"""The seeds of the fuzz target bundle (tests/fuzz/bundle_fuzz.cpp).

Its input: byte 0 (what the target repairs, and the chapter that it commits afterwards), then a
bundle, given as its length and its pieces that are not zeros.
"""

from __future__ import annotations

import random
import struct
import zlib

from .registry import declared, write


# The version of a bundle's format that a seed must carry for the code to read it.
BUNDLE_FORMAT = declared("epub/include/epub/bundle.h", "kBundleFormat")


# The versions of the import rules that a bundle's header page also carries.
# The code that opens a bundle only returns them, so they are numbers of the
# seeds' own: with the importer's, each change to its rules would rewrite
# every seed that holds a bundle.
TEXT_RULES = 12
IMPORT_VERSION = 13


def bundle_input(choices: int, file: bytes) -> bytes:
    """The input that the target receives for a file: its length in units of
    four bytes, and then each run of it that is not zeros, as its position
    (in units of four bytes), its length, and its bytes."""
    assert len(file) % 4 == 0 and len(file) // 4 < 65536
    out = bytearray([choices]) + struct.pack("<H", len(file) // 4)
    at = 0
    while at < len(file):
        if not file[at:at + 4].strip(b"\0"):
            at += 4
            continue
        end = at + 4
        while end < len(file) and end - at < 2000 and file[end:end + 16].strip(b"\0"):
            end += 4
        out += struct.pack("<HH", at // 4, end - at) + file[at:end]
        at = end
    return bytes(out)


def bundle_file(documents: int, pictures: int, strings: bytes, contents: bytes,
                chapters: list[tuple[int, bytes | None]] = (), first_sequence: int = 2, entries: int = 7) -> bytes:
    """A bundle (epub/bundle.h) written in the simplest way: its header
    page, its five tables, its two slots and its segments. The header says
    that the contents table holds `entries` entries. The function
    commits `chapters` one after another, each a chapter's number and its
    segment, or None for a chapter that has no segment."""
    def file_record(number: int, kind: int) -> bytes:
        return struct.pack("<IIIIHHHBB", 1000 + number * 37, 300 + number, 900 + number, 0xC0000000 + number,
                           8 if number % 2 else 0, 0x0800, 20 + number % 30, kind, number % 3)

    tables = [strings, b"".join(file_record(number, 1) for number in range(documents)),
              b"".join(file_record(number, 4) for number in range(pictures)), contents,
              bytes(range(1, 7)) * (documents + pictures) + bytes((documents + 7) // 8)]
    body = b"".join(tables)
    body += bytes(-len(body) % 4096)
    slot_offset = 4096 + len(body)
    used = 24 + 88 * documents
    slot_bytes = used + (-used % 4096)
    data_begin = slot_offset + 2 * slot_bytes

    header = bytearray(4096)
    header[0:4] = b"BNBK"
    struct.pack_into("<HHH", header, 4, BUNDLE_FORMAT, TEXT_RULES, IMPORT_VERSION)
    struct.pack_into("<IIII", header, 12, 123456, 0x5B7A1234, 0xD1EC7000, 0x9AC4A6E0)
    struct.pack_into("<HHH", header, 28, documents, pictures, entries)
    struct.pack_into("<III", header, 36, slot_offset, slot_bytes, data_begin)
    at = 4096
    for number, table in enumerate(tables):
        struct.pack_into("<III", header, 48 + 12 * number, at, len(table), zlib.crc32(table))
        at += len(table)
    header[108:113] = b"seeds"
    struct.pack_into("<I", header, 4092, zlib.crc32(bytes(header[:4092])))

    def slot(sequence: int, data_end: int, records: list[bytes]) -> bytes:
        out = bytearray(slot_bytes)
        out[0:4] = b"BNSL"
        struct.pack_into("<IIIHH", out, 4, sequence, used, data_end, documents, 88)
        for number, record in enumerate(records):
            out[20 + 88 * number:108 + 88 * number] = record
        struct.pack_into("<I", out, used - 4, zlib.crc32(bytes(out[:used - 4])))
        return bytes(out)

    records = [bytes(88)] * documents
    slots = [slot(first_sequence, data_begin, records), slot(first_sequence - 1, data_begin, records)]
    data = bytearray()
    sequence = first_sequence
    in_force = 0
    for number, (chapter, segment) in enumerate(chapters):
        if segment is None:
            record = struct.pack("<BBH", 3, 0, 0) + bytes(84)
        else:
            directory = min(8, len(segment))
            record = struct.pack("<BBHIIIIIII", 1 + number % 2, 0, number, data_begin + len(data), len(segment),
                                 len(segment) - directory, directory, zlib.crc32(segment[len(segment) - directory:]),
                                 3 + number, 1000 + 10 * number)
            record += struct.pack("<6I", *(100 * number + kind for kind in range(6))) + bytes(range(number, number + 32))
            data += segment + bytes(-len(segment) % 512)
        records[chapter] = record
        sequence += 1
        in_force = 1 - in_force
        slots[in_force] = slot(sequence, data_begin + len(data), records)
    return bytes(header) + body + slots[0] + slots[1] + bytes(data)


def make() -> None:
    numbers = random.Random(81)

    def some(count: int) -> bytes:
        return bytes(numbers.randrange(256) for _ in range(count))

    def changed(file: bytes, at: int, value: bytes) -> bytes:
        return file[:at] + value + file[at + len(value):]

    def seed(name: str, choices: int, file: bytes) -> None:
        write("bundle", name, bundle_input(choices, file))

    # Byte 0: 1 repairs the header page's checksum and 2 the slots'; 4, 8
    # and 12 commit a segment of 1, 512 and 700 bytes, and 0 in those bits
    # commits a chapter with no segment; the top four bits select the
    # chapter.
    new = bundle_file(1, 0, b"", b"")
    seed("a-new-bundle-of-one-document", 12, new)
    seed("a-bundle-of-no-documents", 4, bundle_file(0, 0, some(40), some(100)))
    small = bundle_file(5, 3, some(70), some(900), [(2, some(700)), (0, some(512)), (4, None), (2, some(100))])
    seed("five-documents-and-chapters-committed", 0x38, small)
    seed("a-chapter-with-no-segment-committed", 0x10, small)
    seed("a-chapter-committed-again", 0x24, small)
    # Slots of two pages, with a record that spans both pages and chapters
    # on either side of it.
    larger = bundle_file(60, 2, some(30), some(200), [(46, some(600)), (45, some(1)), (47, some(1100)), (59, None)])
    seed("slots-of-two-pages", 0xF8, larger)
    # Slots of four pages. The target commits chapter 0 and then chapter 46,
    # whose record spans the first two pages, so its second commit writes
    # the first, second and fourth pages and leaves the third as it was.
    # Its bytes come from no random draw, so the seeds after it stay as
    # they were.
    seed("slots-of-four-pages", 0x0C,
         bundle_file(150, 1, b"strings", b"contents", [(46, bytes(range(256)) * 2), (149, None)]))
    # Tables that begin partway through a page of the file and continue
    # over the next.
    seed("tables-over-several-pages", 0x1C, bundle_file(5, 100, some(70), some(3000), [(3, some(200))]))

    # Files that are not a bundle, or not a whole one.
    seed("nothing", 0, b"")
    seed("a-page-of-nothing", 0, bytes(4096))
    seed("a-header-page-and-no-more", 0, small[:4096])
    seed("cut-short-in-the-second-slot", 0, small[:14000])
    seed("another-version", 0x0C, changed(small, 4, struct.pack("<H", BUNDLE_FORMAT + 1)))
    seed("another-version-with-its-checksum-mended", 0x0D, changed(small, 4, struct.pack("<H", BUNDLE_FORMAT + 1)))
    seed("a-header-with-a-byte-changed", 0x0C, changed(small, 21, b"\x55"))
    seed("that-header-mended", 0x0D, changed(small, 21, b"\x55"))
    # The slot in force is the first again, after four commits.
    newer = 8192
    older = 12288
    seed("the-newer-slot-spoiled", 0x0C, changed(small, newer + 200, b"\x55"))
    seed("both-slots-spoiled", 0x0C, changed(changed(small, newer + 200, b"\x55"), older + 200, b"\x55"))

    # Headers and slots that pass their checksums once the target repairs
    # them, and state what none should.
    seed("more-documents-than-the-spine-has-records", 0x0F, changed(small, 28, b"\x06"))
    seed("a-table-that-does-not-follow-the-one-before", 0x0F, changed(small, 60, b"\x00\x20"))
    seed("slots-a-page-further-on", 0x0F, changed(small, 37, b"\x30"))
    record = newer + 20 + 2 * 88
    seed("a-chapter-in-a-state-there-is-none-of", 0x0F, changed(small, record, b"\x09"))
    seed("a-chapter-of-which-only-the-start-is-imported", 0x0F, changed(small, record, b"\x05"))
    seed("a-segment-among-the-slots", 0x0F, changed(small, record + 4, struct.pack("<I", 8192)))
    seed("a-segment-that-runs-out-of-the-file", 0x0F, changed(small, record + 8, struct.pack("<I", 900000)))
    seed("a-directory-out-of-its-segment", 0x0F, changed(small, record + 16, struct.pack("<I", 4000)))
    seed("segments-that-end-out-of-the-file", 0x0F, changed(small, newer + 12, struct.pack("<I", 0x7FFFFE00)))
    seed("a-slot-that-says-it-uses-more", 0x0F, changed(small, newer + 8, struct.pack("<I", 4000)))
    seed("sixty-five-thousand-documents-in-a-small-file", 0x0F, changed(small, 28, b"\xff\xff"))
    # A first slot of zeros, and the second with the sequence number that a
    # slot of zeros has: the second is the one in force.
    two = bundle_file(2, 1, some(8), some(20))
    seed("a-blank-first-slot-and-the-second-numbered-nothing", 0x0F,
         changed(changed(two, 8192, bytes(4096)), 12288 + 4, bytes(4)))
    # The largest sequence number: nothing more can be committed.
    seed("the-last-sequence-number", 0x0C,
         bundle_file(3, 0, some(10), some(10), [(1, some(300))], first_sequence=0xFFFFFFFE))
    seed("not-a-bundle", 0x0F, b"<html/>" * 700)

    # Contents whose entries are sound, more of them than the index of them
    # keeps the places of; contents whose last entry does not fit in their
    # table; and contents with fewer entries than the header says. Byte 0
    # makes the index find the entry of document 4 or 5.
    def entry(depth: int, document: int, place: bytes, label: bytes) -> bytes:
        return struct.pack("<BBHH", depth, len(place), document, len(label)) + place + label

    listed = b"".join(entry(number % 4, 0xFFFF if number % 50 == 49 else number // 30, b"p%d" % number * (number % 3),
                            b"%d " % number * (number % 5)) for number in range(300))
    seed("contents-of-three-hundred-entries", 0x40, bundle_file(10, 0, b"", listed, entries=300))
    few = entry(0, 0, b"", b"one") + entry(1, 3, b"two", b"two") + entry(0, 5, b"", b"a label that is cut off")
    seed("contents-whose-last-entry-is-cut-off", 0x40, bundle_file(6, 0, b"", few[:-4], entries=3))
    seed("contents-with-fewer-entries-than-the-header-says", 0x50, bundle_file(6, 0, b"", few, entries=0xFFFF))
