#!/usr/bin/env python3
"""End-to-end check of the chapters `bn-bundle` writes and reads, run by CTest.

A book's bundle holds each chapter of the book as a segment
(epub/segment.h). `bn-bundle write-chapter` writes a segment from text,
with the code the firmware writes segments with; `bn-bundle chapter`
and `bn-bundle find` read a segment with the code the firmware reads
segments with. This script has its own writer and reader, written from
the format and sharing none of that code. It makes up chapters, and
checks the work of each side with the other:

  - this script reads what the tool writes: every block, with its
    style, its items and its characters; every id, both in its block and
    at the place where the chapter gave it; the index's record of each
    block; the pictures' sizes and the languages; and every checksum, of
    each block, each page and the directory. What it reads is the
    chapter that the text described. The chapter's record in the bundle
    agrees with what this script computes: its blocks, its characters,
    its text by class of font family, and the rows of characters it
    uses. Its page of characters holds the characters its text uses,
    except those of any row met after the 120th, which are left out and
    counted, and `bn-bundle chapter` prints them;
  - the tool reads what this script writes: `bn-bundle chapter` prints
    the chapter that the text described, line for line, and `bn-bundle
    find` reports where each block, count of characters, place in the
    source and id is, as this script computes it;
  - the tool writes what it prints of a chapter back as the same
    chapter;
  - the tool reports a segment with a byte changed as damaged.

usage: segment_tool.py BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
from epub_tool import Failure, expect  # noqa: E402

PAGE = 4096
SECTOR = 512
MOST_ITEM = 4088
MOST_BLOCK = 8192  # The most characters a block has.
CARRIED_ON = 1  # The byte of a block's end item when the next block carries the block on.
KINDS = ["paragraph", "heading", "list-item", "picture", "rule", "table-cell"]
LINKS = ["inside", "note", "outside"]
TEXT, STYLE, LINK, ENDLINK, PICTURE, END = 1, 2, 3, 4, 5, 6
INDEX_PAGE, ANCHOR_PAGE, COLUMNS_PAGE, CHARACTERS_PAGE = 0xF0, 0xF1, 0xF2, 0xF3
# The most rows of 256 characters that a page of characters holds, and the
# bit that the directory sets in its count of rows when some characters had
# no room.
MOST_ROWS, ROWS_LEFT_OUT = 120, 0x8000
NO_PICTURE = 0xFFFF
MOST_TABLES, MOST_COLUMNS = 64, 16
# A block's fields, in the order of their bits: the name that bn-bundle
# prints for each, and how its values are packed. The marker's first byte
# holds the marker in its low six bits, and in its high two how many outer
# markers follow the number: each a marker, a number and an offset, packed as
# OUTER_MARKER, and bn-bundle prints their values after the number's.
FIELDS = [("align", "<B"), ("direction", "<B"), ("size", "<H"), ("line", "<Hhhh"), ("indent", "<hhh"),
          ("left", "<hhh"), ("right", "<hhh"), ("before", "<hhh"), ("after", "<hhh"), ("breaking", "<H"),
          ("depths", "<BB"), ("marker", "<BI"), ("table", "<HHHBBBB"), ("width", "<hhh"), ("height", "<hhh"),
          ("starts", "<HHB")]
OUTER_MARKER, MOST_OUTER_MARKERS = "<BIhhh", 3
RECORD = "<BBHIIIIIII6I32s"  # A chapter's record in a slot.
WORDS = ["the ", "quick ", "brown ", "fox ", "café ", "naïve ", "— ", "漢字 ", "\U0001f600 ",
         "jumps ", "αβγ ", "over ", "back\\slash ", "a\ttab "]


# ---- A made-up chapter ----
#
# A chapter is what it records about itself (its state, the reason, the
# length of its source, its languages, the sizes of its pictures) and a list
# of things in the order a document has them:
#
#   ("block", kind, level, source, {field: (values, from_book)})
#   ("text", bytes)
#   ("style", bits, book_bits, family, family_from_book, language, size, letter_spacing)
#   ("link", kind, chapter, fragment)        ("endlink",)
#   ("picture", number, bits, width, height, alt)
#   ("id", name)                             ("end",), or ("end", "carried-on") where the next block carries
#                                            the block on

def words(rng: random.Random, size: int) -> bytes:
    text = ""
    while len(text.encode()) < size:
        text += rng.choice(WORDS)
    return text.encode()


def length(rng: random.Random) -> tuple:
    return (rng.randrange(-100, 300), rng.randrange(0, 300), rng.randrange(0, 6400))


def style_of(rng: random.Random) -> dict:
    """Some of the fields a block may have, each with values chosen at random."""
    style = {}
    if rng.random() < 0.4:
        return style
    for name, packing in FIELDS:
        if rng.random() < 0.25:
            if name == "align":
                values = (rng.randrange(6),)
            elif name == "direction":
                values = (rng.randrange(2),)
            elif name == "line":
                values = (rng.choice([0, 1200, 1500]),) + length(rng)
            elif name == "marker":
                values = (rng.randrange(10), rng.randrange(1 << 32))
                # The outer markers come from a generator of their own, seeded from the marker's values, so that
                # every value drawn after them is the one it would be without them, and the chapters that other
                # tests generate keep the cases they were written to have.
                own = random.Random((values[0] << 32) | values[1])
                for _ in range(own.randrange(MOST_OUTER_MARKERS + 1)):
                    values += (own.randrange(10), own.randrange(1 << 32)) + length(own)
            elif name == "table":
                values = (rng.randrange(9), rng.randrange(700), rng.randrange(30), 1 + rng.randrange(3),
                          1 + rng.randrange(4), rng.randrange(2), 1 + rng.randrange(3))
            elif name == "starts":
                row = rng.randrange(40)
                table = row + rng.randrange(400)
                columns = rng.randrange(256)
                values = (row, table, columns)
            elif packing == "<hhh":
                values = length(rng)
            elif packing == "<H":
                values = (rng.randrange(65536),)
            else:
                values = (rng.randrange(4), rng.randrange(5))
            style[name] = (values, rng.random() < 0.5)
    return style


def with_starts(chapter: dict) -> dict:
    """Returns the chapter with each block in a cell recording how far back its row and its table begin, as the
    importer records it, and with no other block recording it. A row is a run of consecutive blocks in the same row
    of the same table, a table that is in no cell; a block in a table inside a cell belongs to the row it is in. A
    table is a run of consecutive rows. A block in no cell ends both."""
    things = chapter["things"]
    number = 0
    open_row, key, row_first, table_first, first_row = False, None, 0, 0, 0
    for index, thing in enumerate(things):
        if thing[0] != "block":
            continue
        style = dict(thing[4])
        style.pop("starts", None)
        table, row, _, _, _, _, depth = style["table"][0] if "table" in style else (0, 0, 0, 0, 0, 0, 0)
        if depth == 0:
            open_row = False
        else:
            if not open_row:
                open_row, key, row_first, table_first, first_row = True, None, number, number, 0
            elif depth == 1 and key is not None and key[0] != table:
                key, row_first, table_first, first_row = None, number, number, 0
            elif depth == 1 and key is not None and key[1] != row:
                row_first = number
            if depth == 1:
                key = (table, row)
            # A block after the table's first row records how far the first row's cells of the outermost table reach.
            if row_first == table_first and depth == 1:
                first_row = max(first_row, style["table"][0][2] + max(style["table"][0][4], 1))
            columns = 0 if row_first == table_first else min(first_row, 255)
            style["starts"] = ((min(number - row_first, 65535), min(number - table_first, 65535), columns), False)
        things[index] = thing[:4] + (style,)
        number += 1
    return chapter


def with_tables(chapter: dict, seed: int) -> dict:
    """Returns the chapter with runs of its blocks turned into the cells of tables, in rows of two to eighteen cells
    (now and then a cell that spans two columns, or a block one table deeper), and with its blocks then marked as the
    importer marks them."""
    rng = random.Random(seed)
    table = left = row = column = across = 0
    for index, thing in enumerate(chapter["things"]):
        if thing[0] != "block":
            continue
        style = dict(thing[4])
        style.pop("table", None)
        if left == 0 and rng.random() < 0.3:
            table, left, row, column, across = table + 1, 2 + rng.randrange(30), 0, 0, rng.choice([2, 2, 3, 4, 18])
        if left > 0:
            span = 2 if rng.random() < 0.1 else 1
            depth = 2 if rng.random() < 0.1 else 1
            style["table"] = ((table, row, column, 1, span, 0, depth), False)
            column += 1
            if column >= across:
                row, column = row + 1, 0
            left -= 1
        chapter["things"][index] = thing[:4] + (style,)
    return with_starts(chapter)


def make_chapter(seed: int, blocks: int, languages: list[bytes], long_text: bool) -> dict:
    """Makes a chapter of `blocks` blocks, the same for the same seed, in the form that bn-bundle prints: an id comes
    between two blocks or after text or a picture, and text never follows text directly."""
    rng = random.Random(seed)
    spacings = random.Random(seed)  # Draws the letter spacing, so that the rest of the chapter does not depend on it.
    things: list[tuple] = []
    shown: set[int] = set()
    source = 40
    ids = 0

    def an_id() -> None:
        nonlocal ids
        name = b"id-%d" % ids + (b"x" * rng.randrange(150) if rng.random() < 0.3 else b"")
        ids += 1
        things.append(("id", name))

    def some_text(size: int) -> int:
        added = words(rng, size)
        if things[-1][0] == "text":
            things[-1] = ("text", things[-1][1] + added)
        else:
            things.append(("text", added))
        return len(added)

    for _ in range(blocks):
        for _ in range(rng.choice([0, 0, 0, 0, 0, 1, 2])):
            an_id()
        kind = rng.choice([1] * 12 + [2, 2, 3, 3, 4, 5, 6, 6])
        source += rng.randrange(900)
        things.append(("block", kind, 1 + rng.randrange(6) if kind == 2 else 0, source, style_of(rng)))
        if kind == 4:
            number = rng.randrange(40)
            shown.add(number)
            things.append(("picture", number, 0, length(rng), length(rng), words(rng, rng.randrange(100))))
        elif kind != 5:
            room = MOST_BLOCK - 256  # Leaves room for the pictures, and for what words() adds past the size requested.
            for _ in range(1 + rng.randrange(4)):
                if rng.random() < 0.5:
                    things.append(("style", rng.randrange(128), rng.randrange(128), rng.randrange(6),
                                   rng.random() < 0.5, rng.randrange(len(languages) + 1), 600 + rng.randrange(900),
                                   spacings.choice((0, spacings.randrange(-32768, 32768)))))
                link = rng.random() < 0.2
                if link:
                    things.append(("link", rng.randrange(3), rng.randrange(60),
                                   b"" if rng.random() < 0.3 else b"to-%d" % rng.randrange(900)))
                size = rng.randrange(30) if long_text else 9
                size = 9000 + rng.randrange(9000) if size == 0 else 1500 + rng.randrange(3000) if size < 3 else \
                    1 + rng.randrange(300)
                room -= some_text(max(min(size, room), 1))
                if rng.random() < 0.3:
                    an_id()
                    if rng.random() < 0.5:
                        room -= some_text(max(min(1 + rng.randrange(40), room), 1))
                if rng.random() < 0.15:
                    number = NO_PICTURE if rng.random() < 0.2 else rng.randrange(40)
                    if number != NO_PICTURE:
                        shown.add(number)
                    things.append(("picture", number, 1, length(rng), length(rng), b"a picture"))
                    if rng.random() < 0.3:
                        an_id()
                if link:
                    things.append(("endlink",))
        # Now and then a block records that the next block carries it on, which changes only a byte of its end item.
        things.append(("end", "carried-on") if rng.random() < 0.1 else ("end",))
    if rng.random() < 0.6:
        an_id()
    sizes = {number: (100 + number, 200 + number) for number in sorted(shown) if number % 3 != 0}
    return {"state": rng.choice(["whole", "cut-short"]), "reason": rng.randrange(256),
            "source_bytes": source + rng.randrange(5000), "languages": list(languages), "sizes": sizes,
            "things": things}


def printable(text: bytes) -> bytes:
    """Returns text as bn-bundle prints it, with control characters and the backslash written as their numbers."""
    return b"".join(b"\\x%02X" % byte if byte < 0x20 or byte == 0x5C else bytes([byte]) for byte in text)


def to_text(chapter: dict) -> bytes:
    """Returns the chapter as text in the form that bn-bundle prints and reads, without the lines that begin with #."""
    lines = [b"chapter %s %d %d" % (chapter["state"].encode(), chapter["reason"], chapter["source_bytes"])]
    lines += [b"language " + tag for tag in chapter["languages"]]
    lines += [b"size %d %d %d" % (number, *size) for number, size in sorted(chapter["sizes"].items())]
    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            _, kind, level, source, style = thing
            line = b"block %s %d %s" % (KINDS[kind - 1].encode() if kind <= len(KINDS) else b"%d" % kind, level,
                                         b"-" if source is None else b"%d" % source)
            for name, _ in FIELDS:
                if name in style:
                    values, from_book = style[name]
                    line += b" %s=%s%s" % (name.encode(), b",".join(b"%d" % value for value in values),
                                           b"*" if from_book else b"")
            lines.append(line)
        elif what == "text":
            lines.append(b"text " + printable(thing[1]))
        elif what == "style":
            _, bits, book, family, family_book, language, size, spacing = thing
            lines.append(b"style %d %d %d%s %d %d %d" % (bits, book, family, b"*" if family_book else b"", language,
                                                         size, spacing))
        elif what == "link":
            lines.append(b"link %s %d" % (LINKS[thing[1]].encode(), thing[2])
                         + (b" " + printable(thing[3]) if thing[3] else b""))
        elif what == "picture":
            _, number, bits, width, height, alt = thing
            lines.append(b"picture %d %d %d %d %d %d %d %d" % (number, bits, *width, *height)
                         + (b" " + printable(alt) if alt else b""))
        elif what == "id":
            lines.append(b"id " + printable(thing[1]))
        else:
            lines.append(b" ".join(part.encode() for part in thing))
    return b"\n".join(lines) + b"\n"


def facts_of(chapter: dict) -> dict:
    """Works out the facts of a chapter from the things it is made of: for each block, where it began, its kind,
    its breaking bits, and the characters before it and in it; each id's block and place; the characters by class of
    font family, and the rows of characters used; the characters its text uses, by rows of 256, keeping those of the
    first 120 rows met and not those of any later row, which counts as one thing left out; and its tables' columns.

    A table is the run of blocks from a block whose style has the fields "table" and "starts", where "starts"
    records that its table begins with that block, to the next block that has no such fields or begins another
    table. Each column holds its longest word (a run of characters with no space, tab or line end) and its longest
    block, in characters (bytes that are not 10xxxxxx, with a picture counted as one). They are measured over the
    blocks that are one table deep and span one column, and a column past the sixteenth counts as the last. A table
    whose measured columns reach past its first column has a columns page with as many columns as they reach, after
    its last block: before the block that follows it, or before the chapter's last pages. "after" holds the block
    before which the page comes, or None for the end."""
    blocks: list[dict] = []
    ids: list[tuple] = []
    classes = [0] * 6
    rows = bytearray(32)
    characters = 0
    block = None
    family = 0
    tables: list[dict] = []
    left_out = 0
    table = None
    measured = None  # The current block's column, its characters, its longest word, and the current word.
    kept: dict[int, set[int]] = {}  # The characters kept, by row, in the order the rows were met.
    whole = True

    def end_table(before) -> None:
        nonlocal table, left_out
        if table is not None and table["columns"] and max(table["columns"]) >= 1:
            if len(tables) == MOST_TABLES:
                left_out += 1
            else:
                count = max(table["columns"]) + 1
                tables.append({"first": table["first"], "before": before,
                               "columns": [table["columns"].get(i, (0, 0)) for i in range(count)]})
        table = None

    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            style = thing[4]
            in_cell = "table" in style and "starts" in style
            begins = in_cell and style["starts"][0][1] == 0
            if table is not None and (not in_cell or begins):
                end_table(len(blocks))
            if begins:
                table = {"first": len(blocks), "columns": {}}
            measured = None
            if table is not None and in_cell and style["table"][0][6] == 1 and style["table"][0][4] <= 1:
                measured = [min(style["table"][0][2], MOST_COLUMNS - 1), 0, 0, 0]
            breaking = style["breaking"][0][0] & 0xFF if "breaking" in style else 0
            block = {"kind": thing[1], "source": thing[3], "breaking": breaking, "before": characters, "characters": 0}
            blocks.append(block)
            family = 0
        elif what == "text":
            block["characters"] += len(thing[1])
            if block["kind"] != 2:
                classes[family] += len(thing[1])
            for letter in thing[1].decode():
                row = ord(letter) >> 8 if ord(letter) < 65536 else 255
                rows[row // 8] |= 1 << (row % 8)
                if ord(letter) >> 8 in kept or len(kept) < MOST_ROWS:
                    kept.setdefault(ord(letter) >> 8, set()).add(ord(letter))
                else:
                    whole = False
            if measured is not None:
                for byte in thing[1]:
                    if byte & 0xC0 == 0x80:
                        continue
                    measured[1] += 1
                    if byte in b" \t\n\r":
                        measured[2] = max(measured[2], measured[3])
                        measured[3] = 0
                    else:
                        measured[3] += 1
        elif what == "style":
            family = thing[3]
        elif what == "picture":
            block["characters"] += 1
            if measured is not None:
                measured[1] += 1
                measured[3] += 1
        elif what == "id":
            ids.append((thing[1], len(blocks) - 1 if block is not None else len(blocks),
                        block["characters"] if block is not None else 0))
        elif what == "end":
            block["characters"] = max(block["characters"], 1)
            characters += block["characters"]
            block = None
            if measured is not None:
                column, letters, longest, run = measured
                word, line = table["columns"].get(column, (0, 0))
                table["columns"][column] = (max(word, min(max(longest, run), 65535)), max(line, min(letters, 65535)))
                measured = None
    end_table(None)
    left_out += 0 if whole else 1
    return {"blocks": blocks, "ids": ids, "characters": characters, "classes": classes, "rows": bytes(rows),
            "tables": tables, "left_out": left_out, "kept": kept, "whole": whole}


def characters_page(kept: dict[int, set[int]]) -> bytes:
    """Returns a page of characters: for each row, in the order of the rows' numbers, the row's number and a bit for
    each of its 256 characters."""
    page = bytearray()
    for row in sorted(kept):
        bits = bytearray(32)
        for character in kept[row]:
            bits[(character & 0xFF) // 8] |= 1 << (character % 8)
        page += struct.pack("<H", row) + bits
    return bytes(page)


def runs_of(characters: set[int]) -> str:
    """Returns characters as bn-bundle lists them: U+ and the number, with a run of more than one character given as
    its first and last."""
    runs: list[str] = []
    ordered = sorted(characters)
    first = 0
    while first < len(ordered):
        last = first
        while last + 1 < len(ordered) and ordered[last + 1] == ordered[last] + 1:
            last += 1
        runs.append(f"U+{ordered[first]:04X}" if first == last else f"U+{ordered[first]:04X}-U+{ordered[last]:04X}")
        first = last + 1
    return " ".join(runs)


# ---- A segment, written from the format ----

def pack_style(style: dict) -> bytes:
    if not style:
        return b""
    has = book = 0
    fields = b""
    for bit, (name, packing) in enumerate(FIELDS):
        if name in style:
            values, from_book = style[name]
            has |= 1 << bit
            book |= (1 << bit) if from_book else 0
            if name == "marker":
                outer = values[2:]
                fields += struct.pack(packing, values[0] | (len(outer) // 5) << 6, values[1])
                fields += b"".join(struct.pack(OUTER_MARKER, *outer[at:at + 5]) for at in range(0, len(outer), 5))
            else:
                fields += struct.pack(packing, *values)
    return struct.pack("<HH", has, book) + fields


def cut_text(text: bytes, rng: random.Random) -> list[bytes]:
    """Cuts text into items of assorted lengths, each ending at the end of a character."""
    pieces = []
    at = 0
    while at < len(text):
        end = min(len(text), at + rng.choice([1, 7, 200, 1020, MOST_ITEM, MOST_ITEM]))
        while end > at and end < len(text) and (text[end] & 0xC0) == 0x80:
            end -= 1
        if end == at:  # Less than a character was requested: take the whole character.
            end = at + 1
            while end < len(text) and (text[end] & 0xC0) == 0x80:
                end += 1
        pieces.append(text[at:end])
        at = end
    return pieces


def write_segment(chapter: dict, seed: int) -> tuple[bytes, dict]:
    """Writes the chapter's segment, and returns it with what the chapter's record in a slot must hold, apart from
    where the segment is."""
    rng = random.Random(seed)
    facts = facts_of(chapter)
    out = bytearray()
    index = bytearray()  # The index page being filled, and the directory's entries for the index pages.
    index_first = 0
    index_entries = []
    anchors = bytearray()  # The same for the anchor page.
    anchor_ids = 0
    anchor_entries = []
    block_at = block_crc = blocks = ids = 0
    shown: set[int] = set()

    def record(kind: int, byte: int, data: bytes) -> None:
        nonlocal block_crc
        whole = struct.pack("<BBH", kind, byte, len(data)) + data
        block_crc = zlib.crc32(whole, block_crc)
        out.extend(whole)

    def page(kind: int, data: bytes, byte: int = 0) -> int:
        """Writes a page, which is not part of any block, and returns where it is."""
        out.extend(struct.pack("<BBH", kind, byte, len(data)))
        out.extend(data)
        return len(out) - len(data)

    table_entries = []

    def columns_pages(before) -> None:
        """Writes the columns page of a table that ends before this block, or before the chapter's last pages."""
        for table in facts["tables"]:
            if table["before"] == before:
                data = b"".join(struct.pack("<HH", *column) for column in table["columns"])
                where = page(COLUMNS_PAGE, data, len(table["columns"]))
                table_entries.append(struct.pack("<III", table["first"], where, zlib.crc32(data)))

    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            _, kind, level, _, style = thing
            columns_pages(blocks)
            block_at, block_crc = len(out), 0
            record(kind, level, pack_style(style))
        elif what == "text":
            for piece in cut_text(thing[1], rng):
                record(TEXT, 0, piece)
        elif what == "style":
            _, bits, book, family, family_book, language, size, spacing = thing
            record(STYLE, 0, struct.pack("<HHBBHh", bits, book, family | (8 if family_book else 0), language, size,
                                         spacing))
        elif what == "link":
            record(LINK, thing[1], struct.pack("<HB", thing[2], len(thing[3])) + thing[3])
        elif what == "endlink":
            record(ENDLINK, 0, b"")
        elif what == "picture":
            _, number, bits, width, height, alt = thing
            if number != NO_PICTURE:
                shown.add(number)
            record(PICTURE, 0, struct.pack("<HHhhhhhh", number, bits, *width, *height) + alt)
        elif what == "id":
            name, block, into = facts["ids"][ids]
            ids += 1
            entry = bytes([len(name)]) + name + struct.pack("<HI", block, into)
            if len(anchors) + len(entry) > PAGE:
                where = page(ANCHOR_PAGE, anchors)  # Between two items, or two blocks: wherever this id is.
                anchor_entries.append(struct.pack("<IHHI", where, len(anchors), anchor_ids, zlib.crc32(anchors)))
                anchors, anchor_ids = bytearray(), 0
            anchors.extend(entry)
            anchor_ids += 1
        else:
            said = facts["blocks"][blocks]
            end = struct.pack("<BBHI", END, CARRIED_ON if thing[1:] == ("carried-on",) else 0, 8, said["characters"])
            block_crc = zlib.crc32(end, block_crc)
            out.extend(end + struct.pack("<I", block_crc))
            if not index:
                index_first = said["before"]
            index.extend(struct.pack("<IIIBBH", block_at, said["before"], said["source"], said["kind"],
                                     said["breaking"], 0))
            blocks += 1
            if len(index) == PAGE:
                index_entries.append(struct.pack("<III", page(INDEX_PAGE, index), index_first, zlib.crc32(index)))
                index = bytearray()
    columns_pages(None)
    if index:
        index_entries.append(struct.pack("<III", page(INDEX_PAGE, index), index_first, zlib.crc32(index)))
    if anchors:
        where = page(ANCHOR_PAGE, anchors)
        anchor_entries.append(struct.pack("<IHHI", where, len(anchors), anchor_ids, zlib.crc32(anchors)))
    characters_entry = b""
    if facts["kept"]:
        kept = characters_page(facts["kept"])
        characters_entry = struct.pack("<II", page(CHARACTERS_PAGE, kept, len(facts["kept"])), zlib.crc32(kept))
    pictures = b"".join(struct.pack("<HHHBB", number, *chapter["sizes"].get(number, (0, 0)),
                                    1 if number in chapter["sizes"] else 0, 0) for number in sorted(shown))
    directory = struct.pack("<HHHHIIIHH", len(index_entries), len(anchor_entries), len(shown),
                            len(chapter["languages"]), blocks, facts["characters"], chapter["source_bytes"],
                            len(table_entries), len(facts["kept"]) | (0 if facts["whole"] else ROWS_LEFT_OUT))
    directory += b"".join(index_entries) + b"".join(anchor_entries) + pictures + b"".join(table_entries)
    directory += characters_entry
    directory += b"".join(bytes([len(tag)]) + tag for tag in chapter["languages"])
    said = {"state": 1 if chapter["state"] == "whole" else 2, "reason": chapter["reason"], "left_out": facts["left_out"],
            "segment_bytes": len(out) + len(directory), "directory_offset": len(out),
            "directory_bytes": len(directory), "directory_checksum": zlib.crc32(directory), "blocks": blocks,
            "characters": facts["characters"], "classes": facts["classes"], "rows": facts["rows"]}
    return bytes(out) + directory, said


# ---- A bundle's slots, at the offsets that the format specifies ----

def slots_of(data: bytes) -> dict:
    """Returns where a bundle's slots are, which slot is in force, and that slot's bytes."""
    expect(data[:4] == b"BNBK" and struct.unpack_from("<I", data, 4092)[0] == zlib.crc32(data[:4092]),
           "the file's first page is not a bundle's header page")
    documents = struct.unpack_from("<H", data, 28)[0]
    slot_at, slot_bytes, data_begin = struct.unpack_from("<III", data, 36)
    used = 24 + 88 * documents
    best = None
    for slot in (0, 1):
        begin = slot_at + slot * slot_bytes
        whole = data[begin:begin + used]
        if whole[:4] == b"BNSL" and struct.unpack_from("<I", whole, used - 4)[0] == zlib.crc32(whole[:used - 4]):
            sequence = struct.unpack_from("<I", whole, 4)[0]
            if best is None or sequence > best[1]:
                best = (slot, sequence, whole)
    expect(best is not None, "neither slot of the bundle is intact")
    return {"documents": documents, "slot_at": slot_at, "slot_bytes": slot_bytes, "data_begin": data_begin,
            "used": used, "slot": best[0], "sequence": best[1], "bytes": best[2],
            "data_end": struct.unpack_from("<I", best[2], 12)[0]}


def record_of(data: bytes, number: int) -> dict:
    """A chapter's record, from the slot in force."""
    fields = struct.unpack_from(RECORD, slots_of(data)["bytes"], 20 + 88 * number)
    return {"state": fields[0], "reason": fields[1], "left_out": fields[2], "segment_offset": fields[3],
            "segment_bytes": fields[4], "directory_offset": fields[5], "directory_bytes": fields[6],
            "directory_checksum": fields[7], "blocks": fields[8], "characters": fields[9],
            "classes": list(fields[10:16]), "rows": fields[16]}


def commit(data: bytes, number: int, segment: bytes, said: dict) -> bytes:
    """Returns the bundle with a segment appended where its segments end, and with the chapter's record in the other
    slot."""
    slots = slots_of(data)
    begin = slots["data_end"]
    expect(begin % SECTOR == 0 and begin <= len(data), f"the segments end at {begin}, off a sector boundary or past "
           "the file's end")
    grown = bytearray(data[:begin]) + segment
    grown += bytes(-len(grown) % SECTOR)
    slot = bytearray(slots["bytes"])
    struct.pack_into("<I", slot, 4, slots["sequence"] + 1)
    struct.pack_into("<I", slot, 12, len(grown))
    struct.pack_into(RECORD, slot, 20 + 88 * number, said["state"], said["reason"], said["left_out"], begin,
                     said["segment_bytes"], said["directory_offset"], said["directory_bytes"],
                     said["directory_checksum"], said["blocks"], said["characters"], *said["classes"], said["rows"])
    struct.pack_into("<I", slot, slots["used"] - 4, zlib.crc32(bytes(slot[:slots["used"] - 4])))
    other = slots["slot_at"] + (1 - slots["slot"]) * slots["slot_bytes"]
    grown[other:other + slots["used"]] = slot
    return bytes(grown)


# ---- A segment, read from the format ----

def unpack_style(data: bytes) -> dict:
    if not data:
        return {}
    has, book = struct.unpack_from("<HH", data, 0)
    expect(has != 0 and book | has == has, f"a style record has the invalid masks {has:#x} and {book:#x}")
    style = {}
    at = 4
    for bit, (name, packing) in enumerate(FIELDS):
        if has & (1 << bit) and name == "marker":
            first, number = struct.unpack_from(packing, data, at)
            at += struct.calcsize(packing)
            values = (first & 63, number)
            expect(first >> 6 <= MOST_OUTER_MARKERS, f"a style record has {first >> 6} outer markers")
            for _ in range(first >> 6):
                values += struct.unpack_from(OUTER_MARKER, data, at)
                at += struct.calcsize(OUTER_MARKER)
            style[name] = (values, bool(book & (1 << bit)))
        elif has & (1 << bit):
            style[name] = (struct.unpack_from(packing, data, at), bool(book & (1 << bit)))
            at += struct.calcsize(packing)
    expect(at == len(data), f"a style record is {len(data)} bytes, and its fields total {at}")
    return style


def read_segment(data: bytes, record: dict) -> dict:
    """Reads the chapter a segment holds, as the things it is made of, with where each block was found. Raises
    Failure where the bytes do not follow the format, or a checksum fails."""
    expect(record["state"] in (1, 2), f"the chapter's state is {record['state']}")
    segment = data[record["segment_offset"]:record["segment_offset"] + record["segment_bytes"]]
    expect(len(segment) == record["segment_bytes"], "the segment runs past the end of the file")
    end = record["directory_offset"]
    directory = segment[end:end + record["directory_bytes"]]
    expect(end + record["directory_bytes"] == len(segment), "the directory does not end where the segment does")
    expect(zlib.crc32(directory) == record["directory_checksum"], "the directory fails its checksum")
    index_pages, anchor_pages, pictures, languages, blocks, characters, source_bytes, table_count, row_count = \
        struct.unpack_from("<HHHHIIIHH", directory, 0)
    expect((blocks, characters) == (record["blocks"], record["characters"]), "the record and the directory differ")
    # A count of no rows with ROWS_LEFT_OUT set means that the writer did not keep the chapter's characters.
    whole = not row_count & ROWS_LEFT_OUT
    row_count &= ~ROWS_LEFT_OUT
    expect(table_count <= MOST_TABLES and row_count <= MOST_ROWS,
           "the directory's count of tables, or of rows of characters, is too large")
    at = 24
    index: list[tuple] = []
    page_places = set()
    for number in range(index_pages):
        where, first, checksum = struct.unpack_from("<III", directory, at)
        at += 12
        count = min(256, min(blocks, 65536) - 256 * number)
        expect(count > 0, "the directory lists an index page with no block")
        page = segment[where:where + 16 * count]
        expect(zlib.crc32(page) == checksum, f"index page {number} fails its checksum")
        expect(segment[where - 4:where] == struct.pack("<BBH", INDEX_PAGE, 0, len(page)), "an index page's head is "
               "malformed")
        page_places.add(where)
        records = [struct.unpack_from("<IIIBBH", page, 16 * i) for i in range(count)]
        expect(records[0][1] == first and not any(entry[5] for entry in records), "an index page's first entry or its "
               "spare fields are wrong")
        index += records
    ids: list[tuple] = []
    for number in range(anchor_pages):
        where, size, count, checksum = struct.unpack_from("<IHHI", directory, at)
        at += 12
        page = segment[where:where + size]
        expect(0 < size <= PAGE and zlib.crc32(page) == checksum, f"anchor page {number} fails its checksum")
        expect(segment[where - 4:where] == struct.pack("<BBH", ANCHOR_PAGE, 0, size), "an anchor page's head is "
               "malformed")
        page_places.add(where)
        inside = 0
        found = 0
        while inside < size:
            name = page[inside + 1:inside + 1 + page[inside]]
            ids.append((name, *struct.unpack_from("<HI", page, inside + 1 + page[inside])))
            inside += len(name) + 7
            found += 1
        expect(inside == size and found == count, f"anchor page {number} has {found} ids, and the directory states "
               f"{count}")
    sizes = {}
    shown = []
    for _ in range(pictures):
        number, width, height, sized, spare = struct.unpack_from("<HHHBB", directory, at)
        at += 8
        expect(spare == 0 and sized in (0, 1), "a picture's entry in the directory is malformed")
        shown.append(number)
        if sized:
            sizes[number] = (width, height)
    expect(shown == sorted(set(shown)), f"the pictures are not in the order of their numbers: {shown}")
    tables = []
    table_places = set()
    for number in range(table_count):
        first, where, checksum = struct.unpack_from("<III", directory, at)
        at += 12
        kind, count, size = struct.unpack_from("<BBH", segment, where - 4)
        expect(kind == COLUMNS_PAGE and 2 <= count <= MOST_COLUMNS and size == 4 * count, f"table {number}'s page has "
               "a malformed head")
        page = segment[where:where + size]
        expect(zlib.crc32(page) == checksum, f"table {number}'s page fails its checksum")
        expect(not tables or tables[-1]["first"] < first, "the tables are not in the chapter's order")
        table_places.add(where)
        tables.append({"first": first, "columns": [struct.unpack_from("<HH", page, 4 * i) for i in range(count)]})
    kept: set[int] = set()
    characters_place = None
    if row_count:
        characters_place, checksum = struct.unpack_from("<II", directory, at)
        at += 8
        size = 34 * row_count
        expect(segment[characters_place - 4:characters_place] == struct.pack("<BBH", CHARACTERS_PAGE, row_count, size),
               "the page of characters has a malformed head")
        page = segment[characters_place:characters_place + size]
        expect(zlib.crc32(page) == checksum, "the page of characters fails its checksum")
        numbers = [struct.unpack_from("<H", page, 34 * i)[0] for i in range(row_count)]
        expect(numbers == sorted(set(numbers)) and numbers[-1] <= 0x10FF, "the rows of characters are out of order "
               f"or out of range: {numbers[:5]}")
        for i, number in enumerate(numbers):
            bits = page[34 * i + 2:34 * i + 34]
            row = {(number << 8) + n for n in range(256) if bits[n // 8] >> (n % 8) & 1}
            expect(row, f"row {number:#x} of the page of characters has no characters")
            kept |= row
    tags = []
    for _ in range(languages):
        tags.append(directory[at + 1:at + 1 + directory[at]])
        at += 1 + directory[at]
    expect(at == len(directory), "the directory's length differs from the length of its entries")

    # The records, from the first to the directory.
    blocks_read: list[dict] = []
    block = None
    crc = 0
    before = 0
    pages = 0
    at = 0
    while at < end:
        kind, byte, size = struct.unpack_from("<BBH", segment, at)
        body = segment[at + 4:at + 4 + size]
        expect(at + 4 + size <= end, "a record runs into the directory")
        if kind in (INDEX_PAGE, ANCHOR_PAGE):
            expect(at + 4 in page_places and byte == 0, "the records hold a page that the directory does not list")
            pages += 1
            at += 4 + size
            continue
        if kind == COLUMNS_PAGE:
            expect(at + 4 in table_places and block is None, "the records hold a columns page that the directory does "
                   "not list")
            pages += 1
            at += 4 + size
            continue
        if kind == CHARACTERS_PAGE:
            expect(at + 4 == characters_place and block is None, "the records hold a page of characters that the "
                   "directory does not list")
            pages += 1
            at += 4 + size
            continue
        if block is None:
            block = {"kind": kind, "level": byte, "style": unpack_style(body), "offset": at, "before": before,
                     "characters": 0, "items": []}
            crc = zlib.crc32(segment[at:at + 4 + size])
            at += 4 + size
            continue
        if kind == END:
            expect(size == 8 and byte in (0, CARRIED_ON), "a block's end is not 8 bytes, or has an unknown flag")
            said, checksum = struct.unpack("<II", body)
            crc = zlib.crc32(segment[at:at + 8], crc)
            expect(checksum == crc, f"block {len(blocks_read)} fails its checksum")
            expect(said == max(block["characters"], 1), f"block {len(blocks_read)}'s end states {said} characters, "
                   "which its items do not hold")
            expect(said <= MOST_BLOCK, f"block {len(blocks_read)} is longer than a block may be")
            block["characters"] = said
            block["carried_on"] = byte == CARRIED_ON
            before += said
            blocks_read.append(block)
            block = None
            at += 12
            continue
        crc = zlib.crc32(segment[at:at + 4 + size], crc)
        expect(size <= MOST_ITEM, "an item is longer than an item may be")
        if kind == TEXT:
            expect(size > 0 and (body[0] & 0xC0) != 0x80, "a text item begins inside a character")
            body.decode()  # Whole characters, or this raises.
            if block["items"] and block["items"][-1][0] == "text":
                block["items"][-1] = ("text", block["items"][-1][1] + body)
            else:
                block["items"].append(("text", body))
            block["characters"] += size
        elif kind == STYLE:
            bits, book, family, language, run_size, spacing = struct.unpack("<HHBBHh", body)
            expect(family < 16 and language <= languages, "a style item is malformed")
            block["items"].append(("style", bits, book, family & 7, bool(family & 8), language, run_size, spacing))
        elif kind == LINK:
            chapter, name_size = struct.unpack_from("<HB", body, 0)
            expect(size == 3 + name_size and byte < 3, "a link item is malformed")
            block["items"].append(("link", byte, chapter, body[3:]))
        elif kind == ENDLINK:
            expect(size == 0, "a link's end item is malformed")
            block["items"].append(("endlink",))
        elif kind == PICTURE:
            number, bits, *amounts = struct.unpack_from("<HHhhhhhh", body, 0)
            expect(size <= 16 + 255, "a picture's text is too long")
            block["items"].append(("picture", number, bits, tuple(amounts[:3]), tuple(amounts[3:]), body[16:]))
            block["characters"] += 1
        else:
            raise Failure(f"an item of the unknown kind {kind}")
        at += 4 + size
    expect(block is None and at == end, "the records do not end at the directory, between two blocks")
    expect(len(blocks_read) == blocks and before == characters, "the blocks or characters differ from the directory's "
           "counts")
    expect(pages == index_pages + anchor_pages + table_count + (1 if row_count else 0),
           "the records hold pages that the directory does not list")
    expect(len(index) == min(blocks, 65536), "the index does not have a record for each block")
    for number, entry in enumerate(index):
        found = blocks_read[number]
        breaking = found["style"]["breaking"][0][0] & 0xFF if "breaking" in found["style"] else 0
        expect(entry[:2] == (found["offset"], found["before"]) and entry[3:5] == (found["kind"], breaking),
               f"the index's record of block {number} is {entry}")
        found["source"] = entry[2]

    # The things the chapter is made of, with each id in its place.
    things: list[tuple] = []
    waiting = list(ids)

    def ids_as_far_as(number: int, into: int) -> None:
        while waiting and (waiting[0][1] < number or (waiting[0][1] == number and waiting[0][2] <= into)):
            things.append(("id", waiting.pop(0)[0]))

    for number, found in enumerate(blocks_read):
        ids_as_far_as(number, 0)
        things.append(("block", found["kind"], found["level"], found.get("source"), found["style"]))
        into = 0
        for item in found["items"]:
            ids_as_far_as(number, into)
            if item[0] != "text":
                things.append(item)
                into += 1 if item[0] == "picture" else 0
                continue
            text = item[1]
            while text:
                piece = len(text)
                if waiting and waiting[0][1] == number and waiting[0][2] - into < piece:
                    piece = waiting[0][2] - into
                things.append(("text", text[:piece]))
                text = text[piece:]
                into += piece
                ids_as_far_as(number, into)
        ids_as_far_as(number, 1 << 40)
        things.append(("end", "carried-on") if found["carried_on"] else ("end",))
    things += [("id", name) for name, _, _ in waiting]
    return {"state": "whole" if record["state"] == 1 else "cut-short", "reason": record["reason"],
            "source_bytes": source_bytes, "languages": tags, "sizes": sizes, "shown": shown, "things": things,
            "blocks": blocks_read, "ids": ids, "pages": sorted(page_places | table_places), "tables": tables,
            "kept": kept, "whole": whole}


# ---- The comparisons ----

def check_characters(tool: str, bundle: Path, number: int, facts: dict, read: dict, what: str) -> set[int]:
    """Checks that a chapter's page of characters, as this script reads it, holds the characters worked out from its
    text, and that bn-bundle chapter prints them; returns the characters."""
    wanted = set().union(*facts["kept"].values())
    expect(read["kept"] == wanted and read["whole"] == facts["whole"], f"{what}'s page of characters differs from the "
           "characters of its text")
    said = [line for line in run(tool, "chapter", bundle, number).stdout.decode().split("\n")
            if line.startswith("# characters:")]
    expect(said == [f"# characters: {len(wanted)} in {len(facts['kept'])} row{'' if len(facts['kept']) == 1 else 's'}"
                    f"{'' if facts['whole'] else ', and more with no room'}{': ' + runs_of(wanted) if wanted else ''}"],
           f"the characters bn-bundle prints of {what}: {said}")
    return wanted


def run(tool: str, *arguments) -> subprocess.CompletedProcess:
    return subprocess.run([tool, *[str(argument) for argument in arguments]], capture_output=True, check=False)


def printed(tool: str, bundle: Path, number: int) -> bytes:
    """Returns what bn-bundle chapter prints, without the lines that describe the chapter and are not part of it."""
    ran = run(tool, "chapter", bundle, number)
    expect(ran.returncode == 0, f"bn-bundle chapter {number} exited with {ran.returncode}: {ran.stderr.decode()!r}")
    return b"".join(line + b"\n" for line in ran.stdout.split(b"\n")[:-1] if not line.startswith(b"#"))


def same_text(got: bytes, want: bytes, what: str) -> None:
    if got == want:
        return
    got_lines, want_lines = got.split(b"\n"), want.split(b"\n")
    for number, (one, other) in enumerate(zip(got_lines, want_lines)):
        if one != other:
            raise Failure(f"{what}: line {number + 1} is {one[:200]!r}, and the chapter has {other[:200]!r}")
    raise Failure(f"{what}: {len(got_lines)} lines, and the chapter has {len(want_lines)}")


def check_finds(tool: str, bundle: Path, number: int, chapter: dict, offsets: list[int], seed: int,
                many: bool) -> int:
    """Compares bn-bundle find with where each place is according to the chapter's things: at a few places, or at
    many if `many` is true. Returns how many places it looked for."""
    facts = facts_of(chapter)
    blocks = facts["blocks"]
    rng = random.Random(seed)

    def said(what: str, value) -> str:
        ran = run(tool, "find", bundle, number, what, value)
        expect(ran.returncode == 0, f"bn-bundle find {what} {value!r} exited with {ran.returncode}: "
               f"{ran.stderr.decode()!r}")
        return ran.stdout.decode().strip()

    def place(block: int, into: int) -> str:
        if block == len(blocks):
            return f"end block={block} before={facts['characters']}"
        found = blocks[block]
        return (f"block={block} offset={offsets[block]} before={found['before']} source={found['source']} "
                f"kind={found['kind']} breaking={found['breaking']} into={into}")

    looked = 0
    some = {0, len(blocks) - 1}
    if many:
        some |= {255, 256, 257} | {rng.randrange(len(blocks)) for _ in range(6)}
    for block in sorted(block for block in some if 0 <= block < len(blocks)):
        found = blocks[block]
        expect(said("block", block) == place(block, 0), f"find block {block}: {said('block', block)}")
        for into in {0, found["characters"] // 2, found["characters"] - 1}:
            got = said("characters", found["before"] + into)
            expect(got == place(block, into), f"find characters {found['before'] + into}: {got}")
        # The last block that began at or before the place.
        last = max(index for index, other in enumerate(blocks) if other["source"] <= found["source"])
        got = said("source", found["source"])
        expect(got == place(last, 0), f"find source {found['source']}: {got}, and block {last} is the last to begin "
               "at or before it")
        looked += 5
    expect(said("block", len(blocks)) == "none", "bn-bundle find finds a block that the chapter does not have")
    expect(said("characters", facts["characters"]) == place(len(blocks), 0), "bn-bundle find reports the wrong place "
           "after the last character")
    expect(said("source", 0) == place(max([0] + [index for index, other in enumerate(blocks) if other["source"] == 0]),
                                      0), "bn-bundle find reports the wrong place before every block")
    seen = set()
    for name, block, into in facts["ids"]:
        if name in seen or rng.random() < (0.9 if many else 0.98):
            continue
        seen.add(name)
        got = said("id", printable(name).decode())
        expect(got == place(block, into), f"find id {name[:40]!r}: {got}")
        looked += 1
    expect(said("id", "no-such-id") == "none", "bn-bundle find finds an id that the chapter does not have")
    return looked + 4


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        book = epub_tool.books(work)[0]
        bundle = work / "book.bundle"
        ran = run(tool, "make", book, bundle, "--written", 1_795_000_000)
        expect(ran.returncode == 0, f"bn-bundle make exited with {ran.returncode}")
        documents = slots_of(bundle.read_bytes())["documents"]
        expect(documents >= 12, f"the book has only {documents} documents")

        chapters = [make_chapter(1, 40, [], True),
                    with_tables(make_chapter(2, 300, [b"fr", b"grc", b"en-GB"], False), 2),
                    make_chapter(3, 0, [], False), make_chapter(4, 120, [b"de"], True),
                    with_tables(make_chapter(5, 600, [], False), 5)]
        blocks = looked = 0
        for number, chapter in enumerate(chapters):
            text = to_text(chapter)
            facts = facts_of(chapter)
            blocks += len(facts["blocks"])

            # This script reads what the tool writes.
            described = work / f"chapter-{number}.txt"
            described.write_bytes(text)
            ran = run(tool, "write-chapter", bundle, 2 * number, described)
            expect(ran.returncode == 0, f"bn-bundle write-chapter {number} exited with {ran.returncode}: "
                   f"{ran.stderr.decode()!r}")
            data = bundle.read_bytes()
            record = record_of(data, 2 * number)
            read = read_segment(data, record)
            same_text(to_text(read), text, f"chapter {number} as the tool wrote it")
            tables = [{"first": table["first"], "columns": table["columns"]} for table in facts["tables"]]
            expect(read["tables"] == tables, f"chapter {number}'s tables as bn-bundle wrote them: "
                   f"{read['tables'][:3]}, and the chapter's are {tables[:3]}")
            expect((record["blocks"], record["characters"], record["left_out"]) ==
                   (len(facts["blocks"]), facts["characters"], facts["left_out"]), f"chapter {number}'s record: {record}")
            columns = [line for line in run(tool, "chapter", bundle, 2 * number).stdout.split(b"\n")
                       if line.startswith(b"# columns ")]
            expect(columns == [b"# columns of the table at block %d:" % table["first"]
                               + b"".join(b" %d/%d" % column for column in table["columns"]) for table in tables],
                   f"the columns bn-bundle prints of chapter {number}: {columns[:3]}")
            expect(record["classes"] == facts["classes"], f"chapter {number}'s record counts text by class as "
                   f"{record['classes']}, and the chapter has {facts['classes']}")
            expect(record["rows"] == facts["rows"], f"chapter {number}'s record has the wrong count of rows of "
                   "characters")
            wanted = check_characters(tool, bundle, 2 * number, facts, read, f"chapter {number}")
            expect(ran.stdout.decode().startswith(f"blocks={len(facts['blocks'])} characters={facts['characters']} "
                                                  f"bytes={record['segment_bytes']} "),
                   f"bn-bundle write-chapter prints a different summary: {ran.stdout!r}")
            # The tool writes text items of at most a kilobyte, however long the text it was given.
            same_text(printed(tool, bundle, 2 * number), text, f"chapter {number}, written and printed by the tool")
            if facts["blocks"]:
                looked += check_finds(tool, bundle, 2 * number, chapter, [found["offset"] for found in read["blocks"]],
                                      number, number in (1, 4))

            # The tool reads what this script writes.
            segment, said = write_segment(chapter, number)
            data = commit(bundle.read_bytes(), 2 * number + 1, segment, said)
            bundle.write_bytes(data)
            mine = read_segment(data, record_of(data, 2 * number + 1))
            same_text(to_text(mine), text, f"chapter {number} as this wrote it, read here")
            expect(mine["kept"] == wanted, f"chapter {number}'s page of characters, as this script wrote and read it, "
                   "is wrong")
            expect(mine["tables"] == tables, f"chapter {number}'s tables, as this script wrote and read them, are "
                   "wrong")
            same_text(printed(tool, bundle, 2 * number + 1), text, f"chapter {number} as this wrote it")
            if facts["blocks"]:
                looked += check_finds(tool, bundle, 2 * number + 1, chapter,
                                      [found["offset"] for found in mine["blocks"]], number + 100, number == 1)
            info = run(tool, "info", bundle).stdout.decode()
            line = (f"chapter {2 * number + 1}: {'whole' if said['state'] == 1 else 'cut short'}, {said['blocks']} "
                    f"blocks, {said['characters']} characters, {said['left_out']} left out, {len(segment)} bytes at ")
            expect(line in info, f"bn-bundle info has no line beginning {line!r}")

        # The tool writes a chapter that it printed back as the same chapter.
        again = work / "again.txt"
        again.write_bytes(run(tool, "chapter", bundle, 7).stdout)
        ran = run(tool, "write-chapter", bundle, 11, again)
        expect(ran.returncode == 0, "bn-bundle write-chapter of a chapter that it printed exited with "
               f"{ran.returncode}")
        same_text(printed(tool, bundle, 11), to_text(chapters[3]), "a chapter written from what was printed")

        # The chapters written first are unchanged after ten more chapters.
        data = bundle.read_bytes()
        same_text(to_text(read_segment(data, record_of(data, 0))), to_text(chapters[0]), "the first chapter, at the end")

        # The tool reports a segment with a byte changed as damaged, wherever the byte is.
        record = record_of(data, 3)
        heads = {place - back for place in read_segment(data, record)["pages"] for back in (1, 2, 3, 4)}
        changed = 0
        for at in list(range(0, record["directory_offset"], 2999)) + [record["directory_offset"] + 9,
                                                                     record["segment_bytes"] - 1]:
            if at in heads:
                continue  # No checksum covers the four bytes before a page.
            spoiled = bytearray(data)
            spoiled[record["segment_offset"] + at] ^= 0x10
            (work / "spoiled.bundle").write_bytes(spoiled)
            ran = run(tool, "chapter", work / "spoiled.bundle", 3)
            expect(ran.returncode == 1 and b"damaged" in ran.stderr,
                   f"byte {at} of a segment changed: bn-bundle chapter exited with {ran.returncode}, {ran.stderr!r}")
            changed += 1

        # The tool reports each request that it cannot carry out.
        ran = run(tool, "chapter", bundle, 10)
        expect(ran.returncode == 1 and b"not imported" in ran.stderr, "a chapter that has not been imported: "
               f"{ran.stderr!r}")
        ran = run(tool, "chapter", bundle, documents)
        expect(ran.returncode == 1 and b"no chapter" in ran.stderr, "a chapter that the book does not have: "
               f"{ran.stderr!r}")
        (work / "bad.txt").write_bytes(b"chapter whole 0 0\nblock paragraph 0 0\ntext fine\nsomething else\nend\n")
        ran = run(tool, "write-chapter", bundle, 10, work / "bad.txt")
        expect(ran.returncode == 1 and b"bad.txt:4: not a line of a chapter" in ran.stderr,
               f"text that is not a chapter: {ran.returncode} {ran.stderr!r}")
        (work / "bad.txt").write_bytes(b"chapter whole 0 0\ntext outside a block\n")
        ran = run(tool, "write-chapter", bundle, 10, work / "bad.txt")
        expect(ran.returncode == 1 and b"bad.txt:2: misused" in ran.stderr, f"text outside a block: {ran.stderr!r}")
        expect(record_of(bundle.read_bytes(), 10)["state"] == 0, "bn-bundle committed a chapter that it could not "
               "write")
        # A block whose place in the source is not known begins where the block before it began.
        (work / "unplaced.txt").write_bytes(b"chapter whole 0 900\nblock paragraph 0 500\ntext a\nend\n"
                                            b"block paragraph 0 -\ntext b\nend\n")
        ran = run(tool, "write-chapter", bundle, 10, work / "unplaced.txt")
        expect(ran.returncode == 0, f"a block with no place in the source: {ran.returncode} {ran.stderr!r}")
        expect(printed(tool, bundle, 10).count(b"block paragraph 0 500\n") == 2,
               f"bn-bundle prints a block with no place in the source as {printed(tool, bundle, 10)!r}")
        ran = run(tool, "find", bundle, 0, "nothing", 3)
        expect(ran.returncode == 2, f"bn-bundle find with an unknown kind of place exited with {ran.returncode}")

        # A character from each of 125 rows, five more than a page of characters has room for, written by the tool
        # and by this script.
        crowded = {"state": "whole", "reason": 0, "source_bytes": 10, "languages": [], "sizes": {},
                   "things": [("block", 1, 0, 0, {}),
                              ("text", "".join(chr((row << 8) + 0x41) for row in range(1, 126)).encode()),
                              ("end",)]}
        facts = facts_of(crowded)
        expect(len(facts["kept"]) == MOST_ROWS and not facts["whole"], "the script computes the wrong rows for the "
               "crowded chapter")
        (work / "crowded.txt").write_bytes(to_text(crowded))
        ran = run(tool, "write-chapter", bundle, 10, work / "crowded.txt")
        expect(ran.returncode == 0, f"bn-bundle write-chapter of the crowded chapter exited with {ran.returncode}")
        data = bundle.read_bytes()
        expect(record_of(data, 10)["left_out"] == 1, "bn-bundle does not leave out the crowded chapter's rows beyond "
               "the limit")
        check_characters(tool, bundle, 10, facts, read_segment(data, record_of(data, 10)), "the crowded chapter")
        segment, said = write_segment(crowded, 7)
        bundle.write_bytes(commit(bundle.read_bytes(), 10, segment, said))
        data = bundle.read_bytes()
        check_characters(tool, bundle, 10, facts, read_segment(data, record_of(data, 10)),
                         "the crowded chapter as this wrote it")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-bundle and Python agree on {2 * len(chapters)} chapters of {blocks} blocks, each written by one and "
          f"read by the other; on {looked} places searched for in them; and that {changed} segments with a byte "
          "changed are damaged.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
