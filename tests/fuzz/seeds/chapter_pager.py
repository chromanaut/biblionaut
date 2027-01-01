"""The seeds of the fuzz target chapter_pager
(tests/fuzz/chapter_pager_fuzz.cpp).

Its input: byte 0 (whether the target writes the chapter or the input has it,
and how much memory the pager has), the page's height and width, and two bytes
that choose the places for which the target requests pages. Then the items for
the writer, or a segment.
"""

from __future__ import annotations

import struct
import sys

from .registry import E2E, write


def make() -> None:
    sys.path.insert(0, str(E2E))
    import segment_tool
    from reference.segment import write_segment

    # Byte 0: the number of records for a page's lines (8, 16, 64, or one for
    # every line that a page could hold), whether the chooser has the fewest
    # entries, the number of nodes (32, 64, or 256), and whether a line has a
    # height of zero if its block specifies none.
    def head(records: int = 2, few: bool = False, nodes: int = 2, flat: bool = False, height: int = 400,
             width: int = 1200, places: int = 0x1234, given: bool = False, mend: bool = False,
             record: bool = False) -> bytes:
        bits = (1 if given else 0) | (records << 1) | (8 if few else 0) | (nodes << 4)
        bits |= (0x40 if (mend if given else flat) else 0) | (0x80 if record else 0)
        return bytes([bits, (height - 1) // 3, (width - 200) // 8]) + struct.pack("<H", places)

    # Items for the writer: a byte whose low three bits select the kind, and
    # then what that kind needs.
    #
    # `dropped` is the number of the block's first characters that form a drop
    # cap. By the target's rules, the number of lines beside a drop cap is the
    # sum of its first byte and its style's bits, modulo 11: 2 for D and O, 3
    # for E, 10 for W, and 0 for B. Its width is five times its last byte.
    # `carries` means that the block continues the previous block, whose end
    # then records that. `kept` means that the block is kept with the previous
    # one.
    def begin(kind: int = 1, breaking: int = 0, line: int | None = None, before: int | None = None,
              after: int | None = None, indent: int | None = None, left: int | None = None,
              right: int | None = None, dropped: int = 0, carries: bool = False, kept: bool = False,
              as_written: bool = False) -> bytes:
        lengths = [line, before, after, indent, left, right]
        has = sum(1 << bit for bit, length in enumerate(lengths) if length is not None) | (dropped << 6)
        return (bytes([8 if as_written else 0, (kind - 1) | (breaking << 3) | (0x40 if carries else 0) | (0x80 if kept else 0), has])
                + bytes(length for length in lengths if length is not None))

    def said(data: bytes) -> bytes:
        return bytes([1, len(data)]) + data

    def made(sixteens: int, listing: bool = False) -> bytes:
        return bytes([10 if listing else 2, sixteens])

    def style(bits: int) -> bytes:
        return bytes([3, bits])

    def picture(number: int, height: int = 0) -> bytes:
        return bytes([4, number, height])

    def run(count: int) -> bytes:
        return bytes([6, count])

    end, link = bytes([5]), bytes([7])
    page_before, keep_with_next, keep_together = 1, 2, 4

    def written(name: str, things: bytes, **choices) -> None:
        write("chapter_pager", name, head(**choices) + things)

    every = (begin(2, keep_with_next, before=30, after=8) + said(b"A heading") + end
             + begin(1, indent=40, after=6) + said("Text, caf\u00e9 and more of it. ".encode()) + style(1) + made(20)
             + link + said(b"a link") + link + picture(2) + style(2) + said(b" and on.") + end
             + begin(3, left=60, right=30) + made(12) + end
             + begin(4, before=10) + picture(3) + end + begin(4) + picture(4, 90) + end + begin(4) + picture(255) + end
             + begin(4) + said(b"A caption first: ") + picture(5) + end
             + begin(5, line=6, before=12, after=12) + end
             + begin(6, keep_together) + made(30) + end
             + begin(1, page_before, before=50) + said(b"After a break.") + end
             + begin(1) + said(b"   ") + end + begin(1) + made(60) + end)
    written("every-kind-of-thing", every)
    written("every-kind-of-thing-on-short-pages", every, height=91, width=600, places=0x0BAD)
    # The same, with one bit of the chapter changed after the target has laid it
    # out.
    for number, places in enumerate((0x8001, 0x9234, 0xA777, 0xC0DE, 0xFFFF)):
        written(f"one-bit-changed-{number}", every, places=places)
    written("a-few-paragraphs", begin() + said(b"One.") + end + begin(before=10) + said(b"Two.") + end
            + begin() + made(8) + end)
    written("a-block-over-several-pages", begin() + made(180) + end + begin() + made(40) + end, height=130)
    written("a-block-that-outgrows-the-breaker", begin() + made(170) + end + begin() + made(60) + end,
            nodes=0, height=200, width=2000)
    written("lines-kept-together-longer-than-a-page", begin(1, keep_together) + made(200) + end
            + begin(1, keep_with_next) + made(30) + end + begin(1, keep_together) + made(120) + end, height=160)
    written("headings-kept-with-what-follows", b"".join(begin(2, keep_with_next) + said(b"Heading %d" % number) + end
                                                         + begin() + made(18 + number) + end for number in range(9)),
            height=100, places=0x4411)
    written("blocks-kept-with-the-one-before", b"".join(begin(1, keep_with_next if number % 4 == 1 else 0,
                                                              kept=number % 3 != 0, before=number) + made(1 + number % 5)
                                                        + end for number in range(24)), height=150)
    written("a-page-for-every-block", b"".join(begin(1, page_before, before=number) + made(3) + end
                                                 for number in range(12)), height=250)
    written("a-run-of-small-blocks", run(200), height=97, places=0x0777)
    # Paragraphs split into blocks that continue one another, as the importer
    # splits a paragraph that is too long for one block. The last part of the
    # first is a single line, and the second is kept together.
    carried = (begin(1, keep_with_next, indent=40, before=20, after=10) + made(60) + begin(carries=True, before=9)
               + made(60) + begin(carries=True) + said(b"the end.") + end + begin() + made(10) + end
               + begin(1, keep_together) + made(30) + begin(1, keep_together, carries=True) + made(30) + end)
    written("a-paragraph-carried-on-in-blocks", carried, places=0x0315)
    written("a-paragraph-carried-on-in-blocks-on-short-pages", carried, height=91, width=600, places=0x0513)
    # Blocks that keep their white space as written: a listing over several
    # pages, one that continues in a second block, one beside a drop cap, one
    # with a large picture on an indented line, and one whose lines are indented
    # by more than half its width.
    listing = (begin(as_written=True, left=30) + said(b"if x:\n    y = 1\n\tz = 2\n    \n  \n") + made(40, True) + end
               + begin(as_written=True) + made(20, True) + begin(as_written=True, carries=True) + made(20, True) + end
               + begin(dropped=1, as_written=True) + said(b"O  nce\n    upon\n  a time") + made(10, True) + end
               + begin(as_written=True) + said(b"a\n      ") + picture(5) + said(b"  b\n  c") + end
               + begin(as_written=True, left=250, right=250) + said(b" " * 40 + b"far in\n" + b"\t" * 9 + b"further")
               + end + begin() + made(20, True) + end)
    written("spaces-kept-as-written", listing, places=0x0815)
    written("spaces-kept-as-written-on-short-pages", listing, height=91, width=600, places=0x1508)
    # Drop caps, with and without a style of their own.
    written("a-capital-dropped", begin(dropped=1, before=10) + style(4) + said(b"O") + style(0) + said(b"nce ")
            + made(40) + end + begin() + made(20) + end + begin(dropped=1) + said(b"Entered ") + made(30) + end,
            places=0x0102)
    # Drop caps that are pictures. By the target's rules, a picture with an odd
    # number has a size, and the number of lines beside it is its height modulo
    # 11: 4 for picture 1, and 3 for picture 5. Picture 3 has 9, but is wider
    # than the page's text, so the pager does not drop it. Picture 2 has no
    # size.
    written("pictures-dropped", begin(dropped=1, before=10) + picture(1) + said(b"lice ") + made(40) + end
            + begin(dropped=1) + picture(3) + made(20) + end + begin(dropped=1) + picture(2) + made(20) + end
            + begin(4, dropped=1) + picture(5) + said(b" a caption ") + made(10) + end
            + begin(4, dropped=1) + picture(3) + end + begin(dropped=2) + style(1) + picture(1, 30) + made(3) + end,
            places=0x0102)
    written("pictures-dropped-on-short-pages", b"".join(begin(dropped=1) + picture(1 + (number % 6)) + made(6 + number)
                                                        + end + begin() + made(4) + end for number in range(10)),
            height=58, places=0x2468)
    written("capitals-on-short-pages", b"".join(begin(dropped=1) + said(b"E") + style(number & 3) + made(6 + number)
                                                + end + begin() + made(4) + end for number in range(10)),
            height=58, places=0x2468)
    written("a-capital-beside-more-lines-than-its-block-has", begin() + made(4) + end + begin(dropped=1, after=7)
            + said(b"End.") + end + begin(dropped=1) + said(b"E") + end + begin() + made(9) + end
            + begin(dropped=2, line=9) + said("\u201cOne line and a little of another, to be sure.".encode()) + end
            + begin() + made(9) + end, height=120)
    written("a-capital-of-three-characters", begin(dropped=3) + style(1) + said("\u00ab\u00bfDice".encode()) + style(0)
            + made(30) + end + begin(dropped=3) + said(b"Oh") + end + begin(dropped=3) + said(b"O") + style(2)
            + said(b"h, and on. ") + made(20) + end)
    written("a-capital-and-a-picture", begin(dropped=1) + picture(2) + said(b"Once. ") + made(12) + end
            + begin(dropped=2) + said(b"O") + picture(3) + made(12) + end + begin(4, dropped=1) + picture(4, 60) + end
            + begin(4, dropped=1) + said(b"E") + picture(4, 60) + made(8) + end)
    # The pager sets a drop cap that is beside no line as ordinary text in its
    # style: the B's, the second of which a style item cuts short, and an A that
    # follows a style item (an A in the second style is beside no line). The W's
    # are beside too many lines.
    written("a-capital-beside-no-line-and-beside-too-many", begin(dropped=1) + said(b"B") + style(1) + made(30) + end
            + begin(dropped=1) + said(b"W") + style(1) + made(120) + end + begin(dropped=1) + said(b"W") + made(8)
            + end + begin(dropped=2) + said(b"B") + style(1) + said(b"old, and on ") + made(20) + end
            + begin(dropped=1) + style(1) + said(b"A") + style(0) + said(b"nd so on ") + made(20) + end, height=150)
    # A P is 400 wide and beside three lines. If the block's lines are also 400
    # wide, the pager does not drop it.
    written("a-capital-as-wide-as-its-lines", begin(dropped=1, left=250, right=250) + said(b"O") + made(20) + end
            + begin(dropped=1, indent=250, left=200) + said(b"D") + made(20) + end
            + begin(dropped=1, indent=200) + said(b"E") + made(30) + end
            + begin(dropped=1, left=180, right=180) + said(b"P") + said(b"ast ") + made(20) + end
            + begin(dropped=1, left=180, right=179) + said(b"P") + said(b"ast ") + made(20) + end, width=760)
    written("a-capital-in-pieces", begin(dropped=1) + said(b"\xc3") + said(b"\x89tude, ") + made(20) + end
            + begin(dropped=2) + said(b"\xe2\x80") + style(1) + said(b"\x9cO") + made(20) + end
            + begin(dropped=1) + link + said(b"O") + link + said(b"ver ") + made(20) + end
            + begin(dropped=2) + said(b"O\x80\x80\x80\x80 ") + made(10) + end
            + begin(dropped=1) + said(b"\xc3Over ") + made(10) + end
            + begin(dropped=3) + said(b"\xf4\x8f\xbf\xbf\xf4\x8f\xbf\xbf\xf4\x8f\xbf\xbfO ") + made(10) + end)
    written("capitals-kept-together-and-with-the-next", begin(2, keep_with_next, dropped=1) + said(b"Entitled") + end
            + begin(1, keep_together, dropped=1) + said(b"O") + made(60) + end
            + begin(1, page_before, dropped=1, before=20) + said(b"D") + made(40) + end, height=110, records=0)
    written("blocks-enough-for-two-index-pages", run(255) + run(60) + begin() + made(40) + end, height=400)
    written("records-for-eight-lines", begin() + made(120) + end + begin(1, keep_together) + made(60) + end, records=0)
    written("records-for-sixteen-lines", run(40) + begin() + made(100) + end, records=1)
    written("a-record-for-every-line", begin(line=3) + made(200) + end + run(30), records=3, height=300)
    written("the-fewest-entries", begin() + made(160) + end + run(20) + begin() + made(50) + end, few=True)
    written("the-fewest-of-both", begin(line=5) + made(200) + end + run(30), few=True, records=0, height=200)
    written("lines-of-no-height", run(60) + begin() + made(40) + end + begin(line=9) + made(10) + end, flat=True,
            height=40, records=1)
    written("a-page-one-pixel-high", begin() + made(12) + end + run(5), height=1)
    written("lines-as-narrow-as-they-go", begin(left=250, right=250) + made(30)
            + said(b"immeasurablyandindivisiblylongwordswithnowheretobreak") + end, width=200)
    written("a-first-line-far-in", begin(indent=200) + made(40) + end + begin(indent=1) + made(40) + end)
    written("pictures-taller-than-the-page", begin(4) + picture(7) + end + begin(4) + picture(4, 255) + end
            + begin() + said(b"between") + end + begin(4) + picture(5) + end, height=100)
    written("pictures-among-words", begin() + b"".join(said(b"word ") + picture(number) for number in range(20)) + end
            + begin() + picture(1) + picture(2) + picture(3) + end)
    written("text-that-is-not-characters", begin() + said(b"\xff\xfe \xc3 \xe2\x82 caf\xc3") + said(b"\xa9 on \x00 and")
            + said(b"\tsoft\xc2\xadhy\xc2") + said(b"\xadphen\nline\r\nfeeds\n\n\nand \xe2\x80\x8b zero") + end)
    written("styles-in-the-middle-of-words", begin() + b"".join(said(b"ab") + style(number % 4) + said(b"cd ")
                                                                 for number in range(40)) + end, width=400)
    written("nothing-at-all", b"")
    written("a-block-of-nothing", begin() + end)
    written("blocks-of-nothing-but-space", begin() + said(b" ") + end + begin() + said(b"\n\n") + end + begin(5) + end
            + begin() + said(b"  \t ") + end)
    written("things-out-of-turn", said(b"no block") + style(1) + picture(1) + end + link + begin() + link + link + link
            + begin(2) + said(b"a link left open") + link)

    # Segments as bytes, from the writer of the end-to-end tests.
    def given(name: str, segment: bytes, directory: int, mend: bool = True, record: bool = True, **choices) -> None:
        write("chapter_pager", name,
              head(given=True, mend=mend, record=record, **choices) + struct.pack("<H", directory) + segment)

    def changed(segment: bytes, at: int, value: bytes) -> bytes:
        return segment[:at] + value + segment[at + len(value):]

    small = segment_tool.make_chapter(7, 6, [b"fr"], False)
    segment, record = write_segment(small, 1)
    directory = record["directory_bytes"]
    given("a-chapter-as-it-is-written", segment, directory)
    given("a-chapter-on-short-pages", segment, directory, height=61, width=520, records=0, few=True)
    given("a-record-that-does-not-agree", segment, directory, record=False)
    given("a-directory-of-another-length", segment, directory + 12)
    given("text-with-a-byte-changed", changed(segment, 40, b"\x7e"), directory)
    given("an-item-longer-than-may-be", changed(segment, 2 + segment.index(b"\x01\x00", 4), b"\xff\x7f"), directory)
    at = record["directory_offset"]
    given("a-directory-with-a-page-more", changed(segment, at, b"\x02\x00"), directory)
    given("blocks-that-end-early", changed(segment, at + 8, struct.pack("<I", record["blocks"] + 1)), directory)
    given("more-blocks-than-the-index-has", changed(segment, at + 8, struct.pack("<I", 70000)), directory)
    given("nothing-but-a-directory", struct.pack("<HHHHIIIHH", 0, 0, 0, 0, 0, 0, 0, 0, 0), 24)
    given("nothing", b"", 0)
    longer = segment_tool.make_chapter(11, 9, [], True)
    segment, record = write_segment(longer, 1)
    given("a-chapter-of-long-blocks", segment, record["directory_bytes"], height=301, places=0x2468)
    given("a-chapter-of-long-blocks-with-a-byte-changed", changed(segment, len(segment) // 3, b"\x00"),
          record["directory_bytes"], height=301, places=0x2468)

    # Rows of tables, which the pager lays out side by side: three columns, a
    # cell of two blocks, a cell that spans two columns, a row of one cell, and
    # blocks before and after the table. Then a cell of a table inside a cell.
    def cell(text: bytes, table: int, row: int, column: int, span: int = 1, depth: int = 1) -> list[tuple]:
        style = {"table": ((table, row, column, 1, span, 0, depth), False)}
        return [("block", 1, 0, 0, style), ("text", text), ("end",)]

    def plain(text: bytes) -> list[tuple]:
        return [("block", 1, 0, 0, {}), ("text", text), ("end",)]

    words = b"the quick brown fox jumps over a well-known caf\xc3\xa9 "
    things = plain(words * 3)
    for row in range(5):
        things += cell(b"Row %d" % row, 0, row, 0) + cell(words * (1 + row), 0, row, 1)
        things += cell(b"and more", 0, row, 1) if row == 2 else []
        things += cell(words, 0, row, 2) if row != 3 else cell(b"wide " * 20, 0, row, 1, 2)
    things += cell(b"One cell alone", 1, 0, 0) + plain(words * 4)
    table = segment_tool.with_starts({"state": "whole", "reason": 0, "source_bytes": 500, "languages": [],
                                      "sizes": {}, "things": things})
    segment, record = write_segment(table, 1)
    given("rows-of-a-table", segment, record["directory_bytes"], height=400, places=0x0503)
    given("rows-of-a-table-on-short-pages", segment, record["directory_bytes"], height=61, width=520, places=0x1122)
    given("rows-of-a-table-up-to-a-place-in-one", segment, record["directory_bytes"], height=400, places=0x0528)
    things = (cell(b"outer", 0, 0, 0) + cell(b"inner", 1, 0, 0, depth=2) + cell(b"outer again", 0, 0, 1)
              + cell(words, 0, 1, 0) + cell(words, 0, 1, 1))
    inside = segment_tool.with_starts({"state": "whole", "reason": 0, "source_bytes": 500, "languages": [],
                                       "sizes": {}, "things": things})
    segment, record = write_segment(inside, 1)
    given("a-table-inside-a-cell", segment, record["directory_bytes"], places=0x0201)
    # Tables without a columns page: one with a single long cell, one in which
    # every cell after the first spans columns, and a similar one that begins
    # with a picture.
    plate = [("block", 1, 0, 0, {"table": ((2, 0, 0, 1, 1, 0, 1), False)}), ("picture", 1, 0, (0, 0, 0), (0, 0, 0), b""),
             ("end",)]
    things = plain(b"Above.")
    for _ in range(20):
        things += cell(words * 2, 0, 0, 0)
    things += plain(b"Between.") + cell(words, 1, 0, 0) + cell(words, 1, 0, 0) + cell(words * 2, 1, 0, 1, 2)
    things += plain(b"Below.") + plate + cell(words, 2, 0, 0) + cell(words * 2, 2, 0, 1, 3)
    unmeasured = segment_tool.with_starts({"state": "whole", "reason": 0, "source_bytes": 500, "languages": [],
                                           "sizes": {1: (300, 100)}, "things": things})
    segment, record = write_segment(unmeasured, 1)
    given("tables-with-no-columns-page", segment, record["directory_bytes"], height=400, places=0x0503)
