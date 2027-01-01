"""The seeds of the fuzz target segment (tests/fuzz/segment_fuzz.cpp).

Its input: byte 0 (whether the target writes the segment or the input has it,
and what the target repairs or changes), then calls to the writer, or a segment.
"""

from __future__ import annotations

import struct
import sys
import zlib

from .registry import E2E, write


def make() -> None:
    # The writer of the end-to-end tests writes the segments that a seed has as
    # bytes. It follows the description of the format, and shares no code with
    # the code under test.
    sys.path.insert(0, str(E2E))
    import segment_tool
    from reference.segment import write_segment

    # Calls to the writer: a byte whose low four bits select the call, and then
    # the bytes that the call needs.
    end_link, end = bytes([6]), bytes([10])

    def begin(kind: int = 1, mask: int = 0, step: int = 10) -> bytes:
        return bytes([(kind - 1) << 4]) + struct.pack("<HB", mask, step)

    # A block of a table. If its style has both a cell and the start of its
    # table, a byte for the cell follows.
    def cell(column: int, text: bytes, *, starts: bool = False, spans: bool = False, inner: bool = False) -> bytes:
        place = column | (32 if spans else 0) | (64 if inner else 0) | (128 if starts else 0)
        return begin(6, 0x9000, 1) + bytes([place]) + said(text) + end

    def said(data: bytes) -> bytes:
        return bytes([2, len(data)]) + data

    def made(length: int) -> bytes:
        return bytes([3]) + struct.pack("<H", length)

    def style(bits: int, family: int, language: int) -> bytes:
        return bytes([4 | (family << 4)]) + struct.pack("<HB", bits, language)

    def link(kind: int, chapter: int, fragment: bytes) -> bytes:
        return bytes([5 | (kind << 4)]) + struct.pack("<HB", chapter, len(fragment)) + fragment

    def picture(number: int, bits: int, alt: bytes) -> bytes:
        return bytes([7 | (bits << 4)]) + struct.pack("<HB", number, len(alt)) + alt

    def anchor(name: bytes) -> bytes:
        return bytes([8, len(name)]) + name

    def run(count: int) -> bytes:
        return bytes([11]) + struct.pack("<H", count)

    def ids(count: int, length: int) -> bytes:
        return bytes([12, count, length])

    def written(name: str, things: bytes, languages: int = 0, change: int | None = None) -> None:
        choices = (languages << 2) | (0 if change is None else 2)
        write("segment", name, bytes([choices]) + struct.pack("<H", change or 0) + things)

    every = (anchor(b"top") + begin(2, 0x0201, 40) + said(b"A heading") + end
             + begin(1, 0x7FFF, 0) + said("Text, caf\u00e9 and \u6f22\u5b57. ".encode()) + style(0x02, 2, 1)
             + link(1, 7, b"note-1") + said(b"a note") + anchor(b"mid") + end_link
             + picture(9, 1, b"a picture in the line") + style(0, 0, 0) + said(b" and on.") + end
             + anchor(b"between") + anchor(b"mid")
             + begin(3, 0x0C00, 5) + said(b"An item of a list") + end
             + begin(4, 0x6000, 5) + picture(0xFFFF, 0, b"") + picture(3, 0, b"alt") + end
             + begin(5) + end
             + begin(6, 0x1000, 9) + link(2, 0, b"") + said(b"a cell") + end
             + anchor(b"after"))
    written("every-kind-of-thing", every, languages=1)
    written("long-text-in-pieces", begin() + made(4088) + made(4088) + said(b"then a few words ") + made(1019)
            + style(1, 1, 0) + made(1021) + anchor(b"deep") + made(3000) + end + begin() + made(1) + end)
    written("several-index-pages", run(600) + begin(2, 0x0200, 3) + said(b"after them") + end + run(120))
    written("ids-enough-for-several-pages", begin() + b"".join(said(b"word ") + anchor(b"%03d" % number + b"n" * 200)
                                                               for number in range(30)) + end
            + b"".join(anchor(b"between-%03d" % number + b"m" * 180) for number in range(30)) + begin() + end)
    # Ids of 200 bytes, 19 to a page: enough to fill every anchor page that a
    # segment may have, a few more, and then short ones, for which the last page
    # has room.
    written("more-ids-than-are-kept", begin() + said(b"a word") + ids(255, 200) * 9 + ids(200, 200) + ids(5, 1) + end)
    # Tables. The cells of the first are in no order, and it has an empty
    # column, a cell that spans two columns, a table in a cell, a picture, every
    # kind of white space, and columns past the last that the writer measures.
    # The second has a single column, and so no columns page. A block in no cell
    # ends the third. The last ends with the chapter.
    written("tables-with-columns", cell(0, b"a heading", starts=True) + cell(2, b"two words\tand\r\nmore")
            + cell(0, "caf\u00e9 \u6f22\u5b57".encode()) + cell(1, b"a cell of two columns, not measured", spans=True)
            + cell(3, b"a table inside another, not measured", inner=True)
            + begin(6, 0x9000, 1) + bytes([4]) + said(b"ab") + picture(3, 1, b"alt") + said(b"cd ef") + end
            + cell(15, b"the last") + cell(20, b"past the last") + cell(5, b"")
            + cell(0, b"one", starts=True) + cell(0, b"column")
            + cell(0, b"x", starts=True) + cell(1, b"yy") + begin() + said(b"no cell") + end
            + cell(1, b"in a table that has ended") + cell(1, b"zzz zz", starts=True))
    written("more-tables-than-are-kept", b"".join(cell(0, b"a", starts=True) + cell(1, b"b" * (number % 9 + 1))
                                                    for number in range(67)))
    written("more-languages-than-are-kept", begin() + b"".join(style(number, number % 8, number) + said(b"x")
                                                                 for number in range(16)) + end, languages=7)
    written("pictures-by-their-numbers", begin() + b"".join(picture(number, number % 2, b"p")
                                                              for number in (900, 3, 512, 3, 0xFFFF, 77, 0, 0xFFFE)) + end)
    # More pictures than a chapter's directory has room for, which also makes
    # the directory longer than a page.
    written("more-pictures-than-are-kept", begin() + b"".join(picture(3 * number, 0, b"") for number in range(520)) + end)
    written("nothing-at-all", b"")
    written("a-block-of-nothing", begin() + end)
    written("things-out-of-turn", said(b"no block") + end_link + end + begin() + end_link + link(0, 1, b"a")
            + link(0, 2, b"b") + begin(2) + said(b"a link left open") + link(0, 3, b"c"))
    # The same chapter with a bit changed: in a block, in a page, or in the
    # directory.
    for number, change in enumerate((8 * 5, 8 * 60 + 3, 8 * 150 + 1, 8 * 260, 8 * 330 + 7, 8 * 400, 8 * 480 + 2,
                                     8 * 580 + 5, 8 * 650)):
        written(f"one-byte-changed-{number}", every, languages=1, change=change)
    written("a-byte-of-an-index-page-changed", run(300), change=8 * 6000 + 4)

    # Segments as bytes. Byte 0: 1 selects this form, 2 copies the directory's
    # checksum and its counts into the chapter's record, and 4 corrects the
    # checksums of the pages in the directory.
    def given(name: str, choices: int, segment: bytes, directory: int, block: int = 1, place: int = 5,
              looked_for: bytes = b"id-0") -> None:
        write("segment", name, bytes([choices]) + struct.pack("<HHHB", directory, block, place, len(looked_for))
              + looked_for + segment)

    def changed(segment: bytes, at: int, value: bytes) -> bytes:
        return segment[:at] + value + segment[at + len(value):]

    small = segment_tool.make_chapter(7, 6, [b"fr"], False)
    segment, record = write_segment(small, 1)
    directory = record["directory_bytes"]
    given("a-chapter-as-it-is-written", 3, segment, directory)
    given("a-record-that-does-not-agree", 1, segment, directory)
    given("a-directory-of-another-length", 3, segment, directory + 12)
    given("text-with-a-byte-changed", 3, changed(segment, 40, b"\x7e"), directory)
    given("an-item-longer-than-may-be", 3, changed(segment, 2 + segment.index(b"\x01\x00", 4), b"\xff\x7f"), directory)
    at = record["directory_offset"]
    given("a-directory-with-a-page-more", 7, changed(segment, at, b"\x02\x00"), directory)
    given("a-directory-with-pictures-it-has-not", 3, changed(segment, at + 4, b"\x40\x00"), directory)
    given("blocks-that-end-early", 7, changed(segment, at + 8, struct.pack("<I", record["blocks"] + 1)), directory)
    given("nothing-but-a-directory", 3, struct.pack("<HHHHIIIHH", 0, 0, 0, 0, 0, 0, 0, 0, 0), 24)
    given("nothing", 3, b"", 0)

    # Tables. Each that has at least two columns has a columns page.
    tables = segment_tool.with_tables(segment_tool.make_chapter(13, 30, [], False), 13)
    segment, record = write_segment(tables, 4)
    given("tables-and-their-columns", 3, segment, record["directory_bytes"], block=2)

    # A style in a language that the chapter does not name. The segment reader
    # returns the item before it checks the block's checksum.
    styled = {"state": "whole", "reason": 0, "source_bytes": 9, "languages": [b"fr"], "sizes": {},
              "things": [("block", 1, 0, 0, {}), ("style", 1, 1, 2, False, 1, 900, -20), ("text", b"x"), ("end",)]}
    segment, record = write_segment(styled, 3)
    given("a-style-of-a-language-the-chapter-has-not", 3, changed(segment, 13, b"\x09"), record["directory_bytes"])

    # Two index pages and two anchor pages, in few bytes.
    things: list[tuple] = []
    for number in range(270):
        if number % 7 == 0:
            things.append(("id", b"id-%d" % (number // 7) + b"q" * 120))
        things.append(("block", 1, 0, number * 10, {}))
        things.append(("text", b"%d" % number))
        things.append(("end",))
    pages = {"state": "whole", "reason": 0, "source_bytes": 3000, "languages": [], "sizes": {}, "things": things}
    segment, record = write_segment(pages, 2)
    directory = record["directory_bytes"]
    at = record["directory_offset"]
    given("two-index-pages-and-two-anchor-pages", 3, segment, directory, block=260, place=700, looked_for=b"id-38" + b"q" * 120)
    index_page = struct.unpack_from("<I", segment, at + 24)[0]
    anchor_page = struct.unpack_from("<I", segment, at + 24 + 24)[0]
    given("an-index-page-with-a-byte-changed", 3, changed(segment, index_page + 37, b"\x99"), directory, block=2)
    given("an-index-page-changed-and-its-checksum-put-right", 7, changed(segment, index_page + 32, b"\xff\xff\xff\x7f"),
          directory, block=2)
    given("an-anchor-page-with-a-byte-changed", 3, changed(segment, anchor_page + 9, b"Z"), directory)
    given("an-anchor-page-changed-and-its-checksum-put-right", 7, changed(segment, anchor_page, b"\x00"), directory)
    given("an-id-in-a-block-there-is-not", 7, changed(segment, anchor_page + 1 + segment[anchor_page],
                                                      struct.pack("<H", 999)), directory)
    given("a-page-of-another-length-among-the-blocks", 3, changed(segment, index_page - 2, b"\xf0\x0f"), directory)

    # A block with an item of an unknown kind, which the segment reader skips.
    block = struct.pack("<BBH", 1, 0, 0) + struct.pack("<BBH", 9, 5, 3) + b"???" + struct.pack("<BBH", 1, 0, 2) + b"ok"
    block += struct.pack("<BBHI", 6, 0, 8, 2)
    block += struct.pack("<I", zlib.crc32(block))
    index = struct.pack("<IIIBBH", 0, 0, 0, 1, 0, 0)
    body = block + struct.pack("<BBH", 0xF0, 0, 16) + index
    directory_bytes = struct.pack("<HHHHIIIHH", 1, 0, 0, 0, 1, 2, 9, 0, 0) + struct.pack("<III", len(block) + 4, 0, zlib.crc32(index))
    given("an-item-of-a-kind-there-is-none-of", 3, body + directory_bytes, len(directory_bytes), block=0, place=1)
