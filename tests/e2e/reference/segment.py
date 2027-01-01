"""Writes and reads a chapter's segment (epub/segment.h) a second way, and
computes the facts that a segment records.

The writer and the reader follow the format, and share no code with the
firmware's. This module also reads a chapter's record from the bundle's slot
that is in force, and adds a segment and its record to a bundle as the format
requires.

A chapter holds what it records about itself (its state, the reason, the
length of its source, its languages, and the sizes of its pictures) and a list
of things, in the document's order:

  ("block", kind, level, source, {field: (values, from_book)})
  ("text", bytes)
  ("style", bits, book_bits, family, family_from_book, language, size, letter_spacing)
  ("link", kind, chapter, fragment)        ("endlink",)
  ("picture", number, bits, width, height, alt)
  ("id", name)                             ("end",), or ("end", "carried-on") if the next block
                                           continues this one
"""

from __future__ import annotations

import random
import struct
import zlib

from support import Failure, expect

PAGE = 4096
SECTOR = 512
MOST_ITEM = 4088
MOST_BLOCK = 8192  # The most characters that a block holds.
CARRIED_ON = 1  # The byte of a block's end item if the next block continues this one.
KINDS = ["paragraph", "heading", "list-item", "picture", "rule", "table-cell"]
LINKS = ["inside", "note", "outside", "inferred-note", "backlink"]
TEXT, STYLE, LINK, ENDLINK, PICTURE, END = 1, 2, 3, 4, 5, 6
INDEX_PAGE, ANCHOR_PAGE, COLUMNS_PAGE, CHARACTERS_PAGE = 0xF0, 0xF1, 0xF2, 0xF3
# The most rows of 256 characters that a page of characters holds, and the bit
# that the directory sets in its count of rows if some characters had no room.
MOST_ROWS, ROWS_LEFT_OUT = 120, 0x8000
NO_PICTURE = 0xFFFF
MOST_TABLES, MOST_COLUMNS = 64, 16
# A block's fields, in the order of their bits: the name that bn-bundle prints
# for each, and the packing of its values. The low six bits of the marker's
# first byte hold the marker, and its high two bits hold the number of outer
# markers. The outer markers follow the marker's number: each is a marker, a
# number, and an offset, packed as OUTER_MARKER. bn-bundle prints their values
# after the marker's number.
FIELDS = [("align", "<B"), ("direction", "<B"), ("size", "<H"), ("line", "<Hhhh"), ("indent", "<hhh"),
          ("left", "<hhh"), ("right", "<hhh"), ("before", "<hhh"), ("after", "<hhh"), ("breaking", "<H"),
          ("depths", "<BB"), ("marker", "<BI"), ("table", "<HHHBBBB"), ("width", "<hhh"), ("height", "<hhh"),
          ("starts", "<HHB")]
OUTER_MARKER, MOST_OUTER_MARKERS = "<BIhhh", 3
RECORD = "<BBHIIIIIII6I32s"  # A chapter's record in a slot.


def printable(text: bytes) -> bytes:
    """Returns text as bn-bundle prints it, with control characters and the
    backslash written as their numbers."""
    return b"".join(b"\\x%02X" % byte if byte < 0x20 or byte == 0x5C else bytes([byte]) for byte in text)


def to_text(chapter: dict) -> bytes:
    """Returns the chapter as text in the form that bn-bundle prints and reads,
    without the lines that begin with #."""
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
    """Returns the facts of a chapter, computed from its things.

    For each block, they are where the block began, its kind, its breaking bits,
    and the characters before it and in it. For each id, they are its block and
    its place there. The facts also include the characters by class of font
    family, the rows of 256 characters used, the characters that the text uses,
    and the columns of the chapter's tables. The characters that the text uses
    are kept for the first MOST_ROWS rows met. All later rows together count as
    one thing left out.

    A table begins with a block whose style has the fields "table" and "starts",
    where "starts" records that the table begins with that block. It ends before
    the next block that lacks either field or begins another table. Each column
    holds its longest word (a run of characters with no space, tab, or line end)
    and its longest block. Both are in characters: bytes that are not 10xxxxxx,
    with a picture counted as one. They are measured over the blocks that are
    one table deep and span one column, and a column past the last that the
    format allows counts as the last.

    A table has a columns page only if its measured columns reach past the
    first, and the page has as many columns as they reach. The page follows the
    table's last block, before the next block or the chapter's last pages.
    "before" holds the block that the page comes before, or None at the
    chapter's end.
    """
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
    measured = None  # The current block's column, characters, longest word, and current word.
    kept: dict[int, set[int]] = {}  # The characters kept, by row, in the order in which the text uses the rows.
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
            breaking = style["breaking"][0][0] if "breaking" in style else 0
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
    """Returns a page of characters: for each row, in the order of the rows'
    numbers, its number and a bit for each of its 256 characters."""
    page = bytearray()
    for row in sorted(kept):
        bits = bytearray(32)
        for character in kept[row]:
            bits[(character & 0xFF) // 8] |= 1 << (character % 8)
        page += struct.pack("<H", row) + bits
    return bytes(page)


def runs_of(characters: set[int]) -> str:
    """Returns characters as bn-bundle lists them: U+ and the number, with a run
    of several characters given as its first and last."""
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
    """Returns the text cut into items of assorted lengths, each ending at the
    end of a character."""
    pieces = []
    at = 0
    while at < len(text):
        end = min(len(text), at + rng.choice([1, 7, 200, 1020, MOST_ITEM, MOST_ITEM]))
        while end > at and end < len(text) and (text[end] & 0xC0) == 0x80:
            end -= 1
        if end == at:  # The length is less than one character: take the whole character.
            end = at + 1
            while end < len(text) and (text[end] & 0xC0) == 0x80:
                end += 1
        pieces.append(text[at:end])
        at = end
    return pieces


def write_segment(chapter: dict, seed: int) -> tuple[bytes, dict]:
    """Writes the chapter's segment. Returns it with what the chapter's record
    in a slot must hold, except where the segment is."""
    rng = random.Random(seed)
    facts = facts_of(chapter)
    out = bytearray()
    index = bytearray()  # The index page being filled. Its entries in the directory are in index_entries.
    index_first = 0
    index_entries = []
    anchors = bytearray()  # The anchor page being filled.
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
        """Writes a page, which is not part of any block, and returns its
        position."""
        out.extend(struct.pack("<BBH", kind, byte, len(data)))
        out.extend(data)
        return len(out) - len(data)

    table_entries = []

    def columns_pages(before) -> None:
        """Writes the columns page of each table that ends before this block, or
        before the chapter's last pages if it is None."""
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
                where = page(ANCHOR_PAGE, anchors)  # The page lies where this id is: between two items or two blocks.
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
            index.extend(struct.pack("<IIIBHB", block_at, said["before"], said["source"], said["kind"],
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
    """Returns the positions of a bundle's slots, the slot in force, and that
    slot's bytes."""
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
    """Returns a chapter's record from the slot in force."""
    fields = struct.unpack_from(RECORD, slots_of(data)["bytes"], 20 + 88 * number)
    return {"state": fields[0], "reason": fields[1], "left_out": fields[2], "segment_offset": fields[3],
            "segment_bytes": fields[4], "directory_offset": fields[5], "directory_bytes": fields[6],
            "directory_checksum": fields[7], "blocks": fields[8], "characters": fields[9],
            "classes": list(fields[10:16]), "rows": fields[16]}


def commit(data: bytes, number: int, segment: bytes, said: dict) -> bytes:
    """Returns the bundle with a segment added after its last segment, and with
    the chapter's record in the other slot."""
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
    """Returns the chapter that a segment holds, as a list of its things, with
    the position of each block. Raises Failure if the bytes do not follow the
    format or a checksum fails."""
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
    # If ROWS_LEFT_OUT is set and the count of rows is 0, the writer did not
    # keep the chapter's characters.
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
        records = [struct.unpack_from("<IIIBHB", page, 16 * i) for i in range(count)]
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

    # The records, as far as the directory.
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
            body.decode()  # Raises unless the item holds whole characters.
            if block["items"] and block["items"][-1][0] == "text":
                block["items"][-1] = ("text", block["items"][-1][1] + body)
            else:
                block["items"].append(("text", body))
            block["characters"] += size
        elif kind == STYLE:
            # A style that names a font family ends with the family's key, which
            # this function only validates.
            expect(size in (10, 14), "a style item has a wrong size")
            bits, book, family, language, run_size, spacing = struct.unpack_from("<HHBBHh", body, 0)
            expect(size == 10 or 0 < struct.unpack_from("<I", body, 10)[0] < 1 << 31, "a style item's key is invalid")
            expect(family < 16 and language <= languages, "a style item is malformed")
            block["items"].append(("style", bits, book, family & 7, bool(family & 8), language, run_size, spacing))
        elif kind == LINK:
            chapter, name_size = struct.unpack_from("<HB", body, 0)
            expect(size == 3 + name_size and byte < len(LINKS), "a link item is malformed")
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
        breaking = found["style"]["breaking"][0][0] if "breaking" in found["style"] else 0
        expect(entry[:2] == (found["offset"], found["before"]) and entry[3:5] == (found["kind"], breaking),
               f"the index's record of block {number} is {entry}")
        found["source"] = entry[2]

    # The chapter's things, with each id in its place.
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
