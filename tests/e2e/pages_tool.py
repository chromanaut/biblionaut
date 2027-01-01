#!/usr/bin/env python3
"""End-to-end test of `bn-pages`, and so of the chapter pager.

`bn-pages` reads a chapter from a bundle, lays out each block in lines in the
made-up face, and chooses pages among the lines, all with the firmware's code.
This script computes the lines' measures and the pages a second time, from the
chapters that it generates and with none of that code.

The script does not choose where the lines end: lines_tool.py checks whether a
paragraph's lines are the best possible. It checks that each block's lines hold
the block's text in order, and that each line has the width, the height, the
space above, the indentation, and the flags that the block's record requires. It
computes the drop caps, the markers, the pictures, and the cells of tables by
the same rules as the pager.

The script then chooses pages by adding up the heights of the lines over the
whole chapter. It compares them with the pages that `bn-pages` prints going down
from the first line, going up from a line, and for a place, which may be a
block, a number of characters, a position in the source, or an id. It repeats
this on a smaller page, on a page with more lines than a page of the book viewer
holds, and for the three ways through a book of `bn-pages figures`.

The test also checks the pages for an entry of the table of contents and for a
saved place, and the requests that the tool must refuse.

usage: pages_tool.py BN_PAGES BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
import segment_tool  # noqa: E402
from reference.segment import MOST_COLUMNS, facts_of, record_of, to_text  # noqa: E402
from support import Failure, expect, run  # noqa: E402

PICTURE = 0x1A  # The byte that represents a picture among a block's characters.
# The first style that represents an inline picture. The style is this value
# plus the picture's width.
PICTURE_STYLE = 0x8000
AS_WRITTEN = 8  # The bit of a block's `breaking` that keeps its white space as written.
TEXT_SIZE = 16
# The limits on a book's spacing that this test passes to bn-pages: the most for
# a margin, an indent, and a space, in thousandths of the page's width or
# height; the least and the most for a line's height, in thousandths of its
# text's size; and the most that letter spacing may add and remove, in
# thousandths of the text's size. The made-up face ignores letter spacing. None
# means no limit.
LIMITS = (200, 120, 300, 900, 2000, 250, 70)
NO_LIMITS = (None,) * 7
NARROW = b"iljtf.,;:'!|"
WIDE = b"mwMW"


# ---- A chapter's blocks, as this script has them ----

def whole(value: int, by: int) -> int:
    """Returns the quotient, rounded toward zero."""
    return abs(value) // by * (1 if value >= 0 else -1)


def held(value: int, least: int, most: int) -> int:
    return max(least, min(most, value))


def spacing(limits: tuple) -> list:
    """Returns the option that passes the limits to bn-pages."""
    return ["--spacing", ",".join("none" if value is None else str(value) for value in limits)]


def share(thousandths: int | None, of: int, none: int) -> int:
    """Returns the given thousandths of a whole, without the remainder, or
    `none` if there is no limit."""
    return none if thousandths is None else of * thousandths // 1000


def centered(said: dict, left: int, right: int, width: int, page: int) -> tuple[int, int]:
    """Returns the side margins of a block, as `layout::CenteredMargins()`
    computes them.

    The book centers a block if it declares a width and `auto` for both side
    margins (bit 0x40 of `breaking`). Each side then gets half of the room that
    the margins and the width leave on the page, and the right side gets the odd
    unit. The caller applies the limits on margins.
    """
    breaking = said["breaking"][0][0] if "breaking" in said else 0
    spare = page - left - right - width
    if "width" not in said or not breaking & 0x40 or spare <= 0:
        return left, right
    return left + spare // 2, right + spare - spare // 2


def quarters(length: tuple, width: int) -> int:
    """Returns a length in quarters of a pixel: the sum of its three amounts,
    each rounded toward zero. The first amount is in 64ths of the reader's text
    size, whatever the size of the block's text."""
    return whole(length[0] * TEXT_SIZE * 4, 64) + whole(length[1], 2) + whole(length[2] * width, 6400)


def pixels(length: tuple, width: int) -> int:
    return whole(quarters(length, width), 4)


def book_picture(declared_width: tuple, declared_height: tuple, size: tuple | None) -> tuple[int, int]:
    """Returns the width and the height at which a book shows a picture, in CSS
    pixels.

    A side that the document does not declare is in proportion to the picture's
    own size. If the document declares both sides, the picture fits within both.
    An em is 16 pixels, and a percentage declares nothing. Both results are 0 if
    the chapter records no size.
    """
    if size is None or 0 in size:
        return 0, 0
    across, down = size
    wide, high = (max((length[0] * 2 + length[1] + 4) // 8, 0) for length in (declared_width, declared_height))
    shown = high if high > 0 else down
    if wide > 0:
        from_width = (down * wide + across // 2) // across
        shown = min(from_width, high) if high > 0 else from_width
    shown = max(shown, 1)
    return max((across * shown + down // 2) // down, 1), shown


def stands_alone(shown: tuple[int, int]) -> bool:
    """Returns whether an inline picture has a line to itself: whether it is at
    least as high as a drop cap of two lines, or wider than a drop cap may be. A
    picture without a size stays in its line of text."""
    wide, high = shown
    return wide != 0 and (wide > 160 or min(high * 1000 // 16, 65535) >= 1800)


def picture_line(declared: tuple, size: tuple | None, width: int, height: int) -> int:
    """Returns the height of a picture scaled to fit the page. If its size is
    unknown, the height is the declared one, or else 100."""
    line = pixels(declared, width)
    line = line if line > 0 else 100
    if size is not None:
        wide, high = size
        across = width // 4
        line = whole(high * across, wide) if wide > across else high
    return held(min(line, height), 1, 65535)


def inline_width(size: tuple, shown: int, line: int, room: int) -> int:
    """Returns the width of an inline picture in its line, in quarters of a
    pixel, if the book shows it `shown` pixels high. The picture is no higher
    than its line, and its width is in proportion. The width is at most `room`
    pixels, and at most what a style can state."""
    across, down = size
    high = held(shown, 1, held(line, 1, 65535))
    wide = max((across * high + down // 2) // down, 1)
    return min(wide, held(room, 1, 0x7FFF // 4)) * 4


def picture_lines(shown: tuple[int, int]) -> int:
    """Returns how many lines are beside a picture that is a drop cap: as many
    as beside a letter as large as the picture is high, in text of 16 pixels.
    Returns 0 if the picture is wider than 160 pixels or has no size."""
    wide, high = shown
    if wide == 0 or wide > 160:
        return 0
    size = min(high * 1000 // 16, 65535)
    return 0 if size < 1800 else 2 if size <= 4000 else 3


def character_width(first: int, style: int) -> int:
    """Returns the width, in the made-up face, of the character that begins with
    this byte. In a style that represents a picture, the character is as wide as
    the style states."""
    if style >= PICTURE_STYLE:
        return 0 if (first & 0xC0) == 0x80 else style - PICTURE_STYLE
    if (first & 0xC0) == 0x80 or first in (0xCC, 0xCD):
        return 0
    if first in NARROW:
        width = 18
    elif first in WIDE:
        width = 54
    elif 0x41 <= first <= 0x5A:
        width = 44
    elif first == 0x2D:
        width = 22
    elif first >= 0xC0:
        width = 40
    else:
        width = 36
    return width + 4 * style


def table_place(block: dict) -> tuple | None:
    """Returns the place in a table of a block in a cell: the depth of the
    table, the table, the row, the column, and the number of columns that the
    cell spans. Returns None for any other block."""
    if "table" not in block["style"]:
        return None
    table, row, column, _, span, _, depth = block["style"]["table"][0]
    return None if depth == 0 else (depth, table, row, column, max(span, 1))


def starts_of(block: dict) -> tuple | None:
    """Returns the `starts` field of a block in a cell, which begins with how
    many blocks back its row and its table begin. Returns None for a block that
    is not in a cell, or has no such field."""
    if table_place(block) is None or "starts" not in block["style"]:
        return None
    return block["style"]["starts"][0]


def rows_of(blocks: list[dict]) -> list[dict]:
    """Returns the rows of tables. A row is a run of consecutive blocks whose
    records state that their row begins at the same block. Each row has its
    table's first block, and whether any of its blocks is in a table inside a
    cell (`deeper`)."""
    rows: list[dict] = []
    for number, block in enumerate(blocks):
        starts = starts_of(block)
        if starts is None:
            continue
        first = number - starts[0]
        if not rows or rows[-1]["first"] != first or rows[-1]["last"] + 1 != number:
            rows.append({"first": first, "last": number, "table": number - starts[1], "deeper": False,
                         "side": False})
        rows[-1]["last"] = number
        rows[-1]["deeper"] = rows[-1]["deeper"] or table_place(block)[0] > 1
    return rows


def table_of(blocks: list[dict], first: int) -> int:
    """Returns how many columns the first row of a table reaches, with the
    columns that its cells span, over the cells of the outermost table. The
    first row is the run of blocks, from the table's first, whose records state
    that both their row and their table begin there."""
    columns = 0
    for number in range(first, len(blocks)):
        if (starts_of(blocks[number]) or ())[:2] != (number - first, number - first):
            break
        depth, _, _, column, span = table_place(blocks[number])
        if depth == 1:
            columns = max(columns, column + span)
    return columns


def column_edges(columns: int, said: list | None, width: int, gap: int) -> tuple[list, list, int] | None:
    """Returns where each column of a row begins (and where the last column
    ends, plus a gap), the least width of each column, and the gap. Returns None
    if the least widths do not fit and even columns would be narrower than a
    tenth of the page.

    `said` has the longest word and the longest block of each column, in
    characters, as the writer measured them. A character counts as the average
    width of `etaoinshrdlu` in the made-up face.

    A column's least width is one and a half times the width of its longest
    word, but at least a tenth of the page. Its greatest width is that of its
    longest block, but at least its least width. The function uses the first of
    these that fits:

      - every column has its greatest width, and the columns share the rest in
        proportion to those widths;
      - every column has its least width, and the columns share the rest in
        proportion to the differences between their greatest and least widths;
      - every column has the width that it needs, and the columns share the
        rest in proportion to the differences between their least widths and
        their needs. A column needs nine eighths of the width of its longest
        word, of which at most nine characters count, and at least a twentieth
        of the page. If the needs do not fit, the function first halves the gap;
      - the columns that need the most are equally wide, and the others have
        what they need.

    The columns are even if the table has no measurements, or has more than
    MOST_COLUMNS columns. Their least width is then a tenth of the page.
    """
    room = width - gap * (columns - 1)
    narrowest = max(width // 10, 1)
    letter = (sum(character_width(byte, 0) for byte in b"etaoinshrdlu") + 6) // 12
    least = [narrowest] * columns
    if said and columns <= MOST_COLUMNS:
        least, most, need = [], [], []
        for i in range(columns):
            word, line = said[i] if i < len(said) else (0, 0)
            if i == columns - 1:
                for further in said[columns:]:
                    word, line = max(word, further[0]), max(line, further[1])
            least.append(max(narrowest, word * letter * 3 // 2))
            most.append(max(least[-1], line * letter))
            need.append(max(narrowest // 2, min(word, 9) * letter * 9 // 8))
        if sum(least) <= room:
            at_most = sum(most) <= room
            over = room - (sum(most) if at_most else sum(least))
            shares = sum(most) if at_most else sum(most) - sum(least)
            edges = [0]
            for i in range(columns):
                share = most[i] if at_most else most[i] - least[i]
                edges.append(edges[-1] + (most[i] if at_most else least[i]) + over * share // shares + gap)
            return edges, least, gap
    column = room // columns
    if column < narrowest:
        return None
    if not said or columns > MOST_COLUMNS:
        return [i * (column + gap) for i in range(columns + 1)], least, gap
    if sum(need) > room:
        gap //= 2
        room = width - gap * (columns - 1)
    parts = [max(a, b) - b for a, b in zip(least, need)]
    if sum(need) > room:
        # From the column that needs the least, each column has what it needs,
        # as long as every later column could have as much.
        parts = [0] * columns
        left = room
        for done, each in enumerate(sorted(need)):
            if each * (columns - done) > left:
                need = [min(one, left // (columns - done)) for one in need]
                break
            left -= each
    over = room - sum(need)
    edges = [0]
    for i in range(columns):
        edges.append(edges[-1] + need[i] + over * parts[i] // max(sum(parts), 1) + gap)
    return edges, least, gap


def in_cell(left: int, right: int, beside: tuple, gap: int, spare: int) -> tuple[int, int]:
    """Returns the margins of a block inside its cell. A margin on a side with
    another column (`beside`) is at most two gaps. Together, the margins are at
    most `spare`, which is how much wider the cell's columns are than their
    least widths. If they would be wider, they share it in proportion."""
    left, right = (min(margin, 2 * gap) if other else margin for margin, other in zip((left, right), beside))
    spare = max(spare, 0)
    if left + right <= spare:
        return left, right
    left = left * spare // (left + right)
    return left, spare - left


def stretches(block: dict) -> list[int]:
    """Returns the widths of the stretches of a block's characters that a line
    can divide only by cutting a word. Each word is a stretch, and a line may
    also end on either side of a picture or a Chinese character. The words of
    this test have no hyphens, and none is an address."""
    widths = [0]
    for byte, style in zip(block["characters"], block["styles"]):
        if byte in b" \t\r\n" or byte == PICTURE or 0xE3 <= byte <= 0xE9:
            widths.append(0)
        else:
            widths[-1] += character_width(byte, style)
    return widths


def cuts_a_word(characters: bytes, end: int) -> bool:
    """Returns whether a line that ends at `end` cuts a word, as stretches() defines words."""
    if end == len(characters) or characters[end] in b" \t\r\n":
        return False
    before = characters[:end].decode(errors="replace")[-1:]
    after = characters[end:end + 4].decode(errors="replace")[:1]
    return not any(one == chr(PICTURE) or 0x3000 <= ord(one) < 0xA000 for one in (before, after))


def blocks_of(chapter: dict, width: int, height: int, in_order: frozenset = frozenset(),
              limits: tuple = LIMITS) -> list[dict]:
    """Returns each block of a chapter: its characters, the style of each byte,
    and the measures that its record requires on a page whose text has the given
    width and height.

    A row of a table is laid out side by side if the made-up rules allow it,
    except a row whose first block is in `in_order`, and a row with a picture
    wider than its cell. Each block of such a row is in its cell's columns, as
    column_edges() computes them, with the block's own margins inside the cell
    (in_cell()) and no drop cap.
    """
    blocks: list[dict] = []
    block = None
    style = 0
    before = 0
    waiting: list[tuple] = []  # The ids between two blocks, which belong to the start of the next block.
    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            # A drop cap ends at or before `cap_end`: the first picture, or the
            # first style item that has text before it. `cap_run` has the style
            # in the made-up face, and the size, of the last style item without
            # text before it.
            block = {"kind": thing[1], "level": thing[2], "source": thing[3], "style": thing[4], "characters": b"",
                     "styles": [], "pictures": [], "ids": waiting, "before": before, "cap_end": None,
                     "cap_run": (0, 1000)}
            blocks.append(block)
            waiting = []
            style = 0
        elif what == "text":
            block["characters"] += thing[1]
            block["styles"] += [style] * len(thing[1])
        elif what == "style":
            style = (1 if thing[1] & 1 else 0) | (2 if thing[1] & 2 else 0)
            if not block["characters"]:
                block["cap_run"] = (style, thing[6])
            elif block["cap_end"] is None:
                block["cap_end"] = len(block["characters"])
        elif what == "picture":
            if block["cap_end"] is None:
                block["cap_end"] = len(block["characters"])
            # The picture's number, its declared height, its position, and its
            # declared width.
            block["pictures"].append((thing[1], thing[4], len(block["characters"]), thing[3]))
            block["characters"] += bytes([PICTURE])
            block["styles"].append(style)
        elif what == "id":
            (waiting if block is None else block["ids"]).append((thing[1], 0 if block is None else
                                                                 len(block["characters"])))
        elif what == "end":
            block["count"] = max(len(block["characters"]), 1)
            block["carried_on"] = thing[1:] == ("carried-on",)
            before += block["count"]
            block = None
    after_before = 0
    kept = False
    for number, made in enumerate(blocks):
        said = made["style"]
        size = said["size"][0][0] if "size" in said else 1000
        length = lambda name: quarters(said[name][0], width) if name in said else 0  # noqa: E731
        # Each margin is between zero and its limit. The indent is within its
        # own limit, and is added to the margin on the side where lines start,
        # but the line does not start past the page's edge. No line may be
        # narrower than a tenth of the page. If the margins leave too little,
        # the left margin and the start of the first line keep as much as
        # possible.
        most_margin, most_indent, most_space, least_line, most_line, _, _ = limits
        room = width - width // 10
        most = min(share(most_margin, width, width), room)
        margin_left, margin_right = centered(said, length("left"), length("right"), length("width"), width)
        left = held(margin_left, 0, most)
        right = held(margin_right, 0, min(most, room - left))
        indent = held(length("indent"), -share(most_indent, width, width), share(most_indent, width, width))
        from_right = "direction" in said and said["direction"][0][0] != 0
        start = held((right if from_right else left) + indent, 0, room - (left if from_right else right))
        made["left"] = left
        made["rest"] = width - left - right
        made["first"] = width - start - (left if from_right else right)
        # The widths on the page, which a cell does not change.
        made["page_rest"], made["page_first"] = made["rest"], made["first"]
        # If the block specifies no line height, or zero (`line-height:
        # normal`), its lines are one and a quarter times the text's size apart.
        # Otherwise they are as far apart as the block specifies, within limits
        # that are in proportion to the text's size. If the two limits cross,
        # the least applies.
        of_size = lambda thousandths: whole(TEXT_SIZE * size * thousandths, 1_000_000)  # noqa: E731
        line = of_size(1250)
        if "line" in said and any(said["line"][0]):
            multiple, *amounts = said["line"][0]
            line = of_size(multiple) if multiple else pixels(tuple(amounts), width)
            line = max(line if most_line is None else min(line, of_size(most_line)), of_size(least_line or 0))
        # If the record states a drop cap and a picture comes before any
        # character, the picture is the drop cap. It is as high as the lines
        # beside it, whose number depends on the size at which the book shows
        # it. It is not dropped if that size is unknown, too low, or too wide, or
        # if it would leave a line narrower than a tenth of the page.
        made["picture_beside"] = made["picture_narrower"] = 0
        states = (said["breaking"][0][0] >> 8) & 3 if "breaking" in said else 0
        if states and made["pictures"] and made["pictures"][0][2] == 0:
            picture, declared, _, declared_width = made["pictures"][0]
            own = chapter["sizes"].get(picture)
            beside = picture_lines(book_picture(declared_width, declared, own))
            if beside:
                narrower = own[0] * beside * held(line, 1, 65535) * 4 // own[1] + 16
                if made["rest"] >= width // 10 + narrower:
                    made["picture_beside"], made["picture_narrower"] = beside, narrower
        # A block that is a picture, and begins with it, has lines as high as
        # the picture, unless the picture is a drop cap.
        made["text_line"] = held(line, 1, 65535)
        if made["kind"] == 4 and made["pictures"] and made["pictures"][0][2] == 0:
            picture, declared, _, _ = made["pictures"][0]
            line = picture_line(declared, chapter["sizes"].get(picture), width, height)
        made["picture_line"] = held(line, 1, 65535)
        made["line"] = made["text_line"] if made["picture_beside"] else made["picture_line"]
        most_space = min(share(most_space, height, 65535), 65535)
        space = held(pixels(said["before"][0], width), 0, most_space) if "before" in said else 0
        breaking = said["breaking"][0][0] if "breaking" in said else 0
        # A block that continues the previous block belongs to the same
        # paragraph. No space is between them, and the first line is kept with
        # the line before if the paragraph's lines are kept together.
        made["carries"] = bool(breaking & 0x80)
        made["together"] = bool(breaking & 4)
        made["gap"] = 0 if made["carries"] else held(space + after_before, 0, 65535)
        made["kept"] = made["together"] if made["carries"] else kept or bool(breaking & 0x800)
        made["starts"] = number == 0 or bool(breaking & 1)
        made["heading"] = made["kind"] == 2 or bool(breaking & 2)
        after_before = held(pixels(said["after"][0], width), 0, most_space) if "after" in said else 0
        kept = bool(breaking & 2)
        # The drop cap has as many of the block's first characters as the record
        # states. A character is a lead byte and as many continuation bytes as
        # the lead byte announces. Two or three lines are beside the drop cap,
        # depending on its size. The characters are not dropped if they are too
        # small, or if they would leave a line narrower than a tenth of the
        # page.
        before_end = made["characters"] if made["cap_end"] is None else made["characters"][:made["cap_end"]]
        capital = 0
        for _ in range((breaking >> 8) & 3):
            if capital == len(before_end):
                break
            lead = before_end[capital]
            more = 3 if lead >= 0xF0 else 2 if lead >= 0xE0 else 1 if lead >= 0xC0 else 0
            capital += 1
            while more and capital < len(before_end) and (before_end[capital] & 0xC0) == 0x80:
                capital += 1
                more -= 1
        cap_style, cap_size = made["cap_run"]
        beside = 0 if capital == 0 or cap_size < 1800 else 2 if cap_size <= 4000 else 3
        narrower = sum(character_width(byte, cap_style) for byte in before_end[:capital]) * beside + 16
        # The first line loses its indent, so the lines beside the drop cap are
        # measured from the width of the later lines.
        if made["rest"] < width // 10 + narrower:
            beside = 0
        made["says"] = bool((breaking >> 8) & 3)
        made["beside"] = beside
        made["capital"] = capital if beside else 0
        made["narrower"] = narrower if beside else 0
        if made["picture_beside"]:
            # The picture is one character of the block.
            made["beside"], made["capital"], made["narrower"] = made["picture_beside"], 1, made["picture_narrower"]
    gap = TEXT_SIZE * 2
    # The measurements that the writer makes of each table's columns.
    said = {table["first"]: table["columns"] for table in facts_of(chapter)["tables"]}
    # Places the blocks of the rows that are laid out side by side in their
    # cells.
    for row in rows_of(blocks):
        for number in range(row["first"], row["last"] + 1):
            blocks[number]["row"] = row
        columns = table_of(blocks, row["table"])
        if row["deeper"] or columns == 0 or row["first"] in in_order or gap * (columns - 1) >= width:
            continue
        first = blocks[row["first"]]
        shared = column_edges(columns, said.get(row["table"]), width, gap)
        if shared is None:
            continue
        edges, least, between = shared
        row["side"] = True
        from_right = "direction" in first["style"] and first["style"]["direction"][0][0] != 0
        for number in range(row["first"], row["last"] + 1):
            block = blocks[number]
            _, _, _, at, span = table_place(block)
            at = min(at, columns - 1)
            span = min(span, columns - at)
            cell = edges[at + span] - edges[at] - between
            start = edges[at]
            cell_left = width - start - cell if from_right else start
            own_left = held(block["left"], 0, width - block["rest"])
            # Whether the cell has another column before it and after it, in the
            # row's direction.
            beside = (at > 0, at + span < columns)
            left, right = in_cell(own_left, width - block["rest"] - own_left, beside[::-1] if from_right else beside,
                                  between, cell - sum(least[at:at + span]) - between * (span - 1))
            room = cell - left - right
            block["cell"] = (cell_left + left, room)
            indent = block["rest"] - block["first"] if block["first"] < block["rest"] else 0
            block["rest"] = room
            block["first"] = room - indent if indent < room else room
            block["beside"] = block["capital"] = block["narrower"] = 0
            block["line"] = block["picture_line"]
    # `lone` has the inline pictures with a line to themselves, by position,
    # with the height of each line. A block has at most eight, and none if it
    # has a drop cap. The first picture of a block that is a picture is not one
    # of them.
    for made in blocks:
        made["lone"] = {}
        for picture, declared, at, declared_width in made["pictures"] if not made["beside"] else []:
            if len(made["lone"]) == 8:
                break
            own = chapter["sizes"].get(picture)
            if not (at == 0 and made["kind"] == 4) and stands_alone(book_picture(declared_width, declared, own)):
                made["lone"][at] = picture_line(declared, own, width, height)
    # The pager draws the other inline pictures in their lines, each in a style
    # that represents its width. This excludes a drop cap, and the first picture
    # of a block that is a picture. Each is no higher than the block's lines. It
    # is no wider than the block's narrowest line, or than the room in its cell
    # less the first line's indent. A picture without a known size keeps the
    # style of its text.
    for made in blocks:
        dropped = made["picture_beside"] and made["beside"]
        for picture, declared, at, declared_width in made["pictures"]:
            if at in made["lone"] or (at == 0 and (dropped or made["kind"] == 4)):
                continue
            own = chapter["sizes"].get(picture)
            _, shown = book_picture(declared_width, declared, own)
            if shown == 0:
                continue
            indent = max(made["page_rest"] - made["page_first"], 0)
            room = made["cell"][1] - indent if "cell" in made else min(made["page_first"], made["page_rest"])
            if made["beside"]:
                room = made["rest"] - made["narrower"]
            made["styles"][at] = PICTURE_STYLE + inline_width(own, shown, made["text_line"], whole(room, 4))
    # Compares whole pixels, because a picture can round to exactly the width of
    # its cell at its height on the page.
    wide = set()
    captions = set()
    for number, made in enumerate(blocks):
        for picture, declared, at, _ in made["pictures"] if "cell" in made else []:
            own = chapter["sizes"].get(picture)
            if own and (at in made["lone"] or (at == 0 and made["kind"] == 4)):
                high = picture_line(declared, own, width, height)
                across = max(1, (own[0] * high + own[1] // 2) // own[1])
                if min(across, width // 4) > max(1, made["cell"][1] // 4):
                    row = made["row"]
                    wide.add(row["first"])
                    if number == row["first"] < row["last"] and not made["characters"][:at].strip(b" \t\r"):
                        captions.add(number + 1)
    if wide:
        blocks = blocks_of(chapter, width, height, in_order | wide, limits)
        for number in captions:
            blocks[number]["kept"] = True
    return blocks


# ---- The output of bn-pages ----

def unescaped(text: bytes) -> bytes:
    out = bytearray()
    at = 0
    while at < len(text):
        if text[at] == 0x5C:
            number = text[at + 2:at + 4]
            expect(text[at + 1:at + 2] == b"x" and len(number) == 2 and all(digit in b"0123456789ABCDEF"
                                                                         for digit in number),
                   f"a backslash that does not begin a \\xNN escape in {text[:60]!r}")
            out.append(int(number, 16))
            at += 4
        else:
            out.append(text[at])
            at += 1
    return bytes(out)


def line_of(printed: bytes) -> dict:
    """Returns the fields of a line that bn-pages printed."""
    fields, _, text = printed.partition(b" |")
    words = fields.split(b" ")
    # A line of a row laid out side by side also has its position in the row and
    # the width of its cell inside the margins (`cell`). An indented line has
    # its indentation (`indent`).
    named = dict(zip(words[7::2], words[8::2]))
    expect(len(words) % 2 == 1 and set(named) <= {b"cell", b"indent"}, f"a line printed as {printed!r}")
    left, _, room = named.get(b"cell", b"0+0").partition(b"+")
    cell = (int(left), int(room))
    block, begin, end, width, height, gap, flags = words[:7]
    # A digit among the flags is the number of lines beside a drop cap, from
    # this line down.
    return {"block": int(block), "begin": int(begin), "end": int(end), "width": int(width), "height": int(height),
            "gap": int(gap), "keep": b"k" in flags, "starts": b"s" in flags, "hyphen": b"h" in flags,
            "last": b"l" in flags, "beside": int(bytes(flag for flag in flags if 0x30 <= flag <= 0x39) or b"0"),
            "row": b"r" in flags, "picture": b"p" in flags, "cell": cell, "indent": int(named.get(b"indent", b"0")),
            "text": unescaped(text)}


def lines_printed(tool: str, bundle: Path, chapter: int, geometry: list) -> list[tuple[dict, list[dict]]]:
    """Returns every block of a chapter with its lines, as bn-pages lines prints them."""
    ran = run(tool, "lines", bundle, chapter, *geometry)
    expect(ran.returncode == 0, f"bn-pages lines {chapter} exited with {ran.returncode}: {ran.stderr.decode()!r}")
    blocks: list[tuple[dict, list[dict]]] = []
    for printed in ran.stdout.split(b"\n")[:-1]:
        if printed.startswith(b"block "):
            words = printed.split(b" ")
            # The block's marker and the markers of its outer items, each after
            # its name.
            named = [(words[at], words[at + 1].decode()) for at in range(12, len(words) - 1, 2)]
            blocks.append(({"block": int(words[1]), "kind": int(words[3]), "level": int(words[5]),
                            "characters": int(words[7]), "before": int(words[9]), "lines": int(words[11]),
                            "marker": "".join(text for name, text in named if name == b"marker"),
                            "outer": [text for name, text in named if name == b"outer"]}, []))
        else:
            blocks[-1][1].append(line_of(printed))
    return blocks


def page_printed(ran: subprocess.CompletedProcess, what: str) -> dict | None:
    """Returns the fields of a page that bn-pages printed, or None for "no page"."""
    expect(ran.returncode == 0, f"{what} exited with {ran.returncode}: {ran.stderr.decode()!r}")
    printed = [line for line in ran.stdout.split(b"\n")[:-1] if not line.startswith(b"#")]
    if printed == [b"no page"]:
        return None
    words = printed[0].decode().split(" ")
    expect(words[0] == "page" and words[1] == "chapter" and len(words) in (12, 13), f"{what} printed {printed[0]!r}, "
           "which is not a page")
    return {"chapter": int(words[2]), "from": words[4], "to": words[6], "lines": int(words[8]),
            "height": int(words[10]), "way": words[11], "text": [line_of(line) for line in printed[1:]]}


# ---- The lines, checked against the chapter ----

def marker_text(style: dict) -> str:
    """Returns the marker of a block, or an empty string if its record has none."""
    if "marker" not in style:
        return ""
    return text_of_marker(*style["marker"][0][:2])


def outer_texts(style: dict) -> list[str]:
    """Returns the markers of a block's outer items, without those that have no text."""
    values = style["marker"][0][2:] if "marker" in style else ()
    texts = [text_of_marker(values[at], values[at + 1]) for at in range(0, len(values), 5)]
    return [text for text in texts if text]


def text_of_marker(kind: int, number: int) -> str:
    """Returns a marker as CSS's predefined counter styles write it: a bullet,
    or a number and a period. A number with a leading zero has at least two
    digits. Letters begin at 1, and aa comes after z. Roman numerals are for 1
    to 3999. A number that its style cannot write has decimal digits."""
    if kind in (1, 2, 3):
        return ["•", "◦", "▪"][kind - 1]
    if kind == 4 or (kind in (6, 7) and number == 0) or (kind in (8, 9) and not 1 <= number <= 3999):
        return f"{number}."
    if kind == 5:
        return f"{number:02d}."
    if kind in (6, 7):
        letters = ""
        while number:
            number, place = divmod(number - 1, 26)
            letters = chr((ord("a") if kind == 6 else ord("A")) + place) + letters
        return letters + "."
    if kind in (8, 9):
        numerals = ""
        for value, symbol in ((1000, "m"), (900, "cm"), (500, "d"), (400, "cd"), (100, "c"), (90, "xc"), (50, "l"),
                              (40, "xl"), (10, "x"), (9, "ix"), (5, "v"), (4, "iv"), (1, "i")):
            numerals += symbol * (number // value)
            number %= value
        return (numerals if kind == 8 else numerals.upper()) + "."
    return ""


def written_indent(block: dict, at: int, begin: int, first: bool) -> int:
    """Returns the width of the spaces before the line that begins at `begin`.
    `at` is where the previous line ends, or where the block's first line may
    begin. A tab extends to the next multiple of eight spaces. The width is 0 if
    the line does not begin the block or follow a line end in the text."""
    before, line_end, spaces = block["characters"][at:begin].rpartition(b"\n")
    if not first and not line_end:
        return 0
    width = 0
    for offset in range(begin - len(spaces), begin):
        space = 18 + 4 * block["styles"][offset]
        width = (width // (8 * space) + 1) * 8 * space if block["characters"][offset] == 9 else width + space
    return width


def check_indent(here: str, line: dict, block: dict, at: int, begin: int, first: bool) -> None:
    """Checks a line's indentation. The line's own text begins at `begin`, which is after the drop cap if the line has
    one."""
    as_written = "breaking" in block["style"] and block["style"]["breaking"][0][0] & AS_WRITTEN
    if not as_written or line["begin"] == line["end"]:
        expect(line["indent"] == 0, f"{here}: the line is {line['indent']} in, and the block keeps no spaces")
        return
    narrowest = min(block["rest"], block["first"] if "indent" in block["style"] else block["rest"])
    narrowest = block["rest"] - block["narrower"] if block["beside"] else narrowest
    most = min(written_indent(block, at, begin, first), narrowest // 2)
    word = 0
    for offset in range(begin, len(block["characters"])):
        if block["characters"][offset] in b" \t\r\n":
            break
        word += character_width(block["characters"][offset], block["styles"][offset])
    # If the first word does not fit after all of the spaces, the indentation depends on where the word may break. This
    # script does not compute that, and checks only that the indentation is not too wide.
    expect(line["indent"] == most if most + word <= narrowest else line["indent"] <= most, f"{here}: the line is "
           f"{line['indent']} in, its spaces are {most} wide, and its first word is {word}, on lines of {narrowest}")


def check_lines(what: str, printed: list, blocks: list[dict], width_of=None) -> list[dict]:
    """Checks the lines that bn-pages printed for each block, and returns every
    line of the chapter, in order.

    `width_of`, given a block and one of its lines, returns the width that the
    line must have, or None if it cannot tell. Without `width_of`, the width is
    the sum of the line's characters in the made-up face.
    """
    expect(len(printed) == len(blocks), f"{what}: bn-pages prints {len(printed)} blocks, and the chapter has "
           f"{len(blocks)}")
    every: list[dict] = []
    for number, ((head, lines), block) in enumerate(zip(printed, blocks)):
        where = f"{what}, block {number}"
        expect((head["block"], head["kind"], head["level"], head["characters"], head["before"], head["lines"]) ==
               (number, block["kind"], block["level"], block["count"], block["before"], len(lines)),
               f"{where}: bn-pages prints the block as {head}")
        expect(head["marker"] == marker_text(block["style"]) and head["outer"] == outer_texts(block["style"]),
               f"{where}: bn-pages prints the marker {head['marker']!r} and the outer markers {head['outer']!r}, "
               f"and the block's record has {block['style'].get('marker')}")
        expect(lines, f"{where}: bn-pages prints no line")
        characters = block["characters"]
        beside, capital, narrower = block.get("beside", 0), block.get("capital", 0), block.get("narrower", 0)
        # A picture with a line to itself is alone on that line, which is as
        # high as the picture.
        lone = block.get("lone", {})
        alone = [line["begin"] in lone and line["end"] == line["begin"] + 1 for line in lines]
        for at in lone:
            expect(any(line["begin"] == at and line["end"] == at + 1 for line in lines), f"{where}: the picture at "
                   f"{at} has no line of its own: {[(line['begin'], line['end']) for line in lines]}")
        at = 0
        for index, line in enumerate(lines):
            here = f"{where}, line {index}"
            expect(line["block"] == number and at <= line["begin"] <= line["end"] <= len(characters),
                   f"{here}: the line runs from {line['begin']} to {line['end']}, and the previous line ends at {at}")
            # The first line beside a drop cap begins with the drop cap. Its
            # width counts only the text after the drop cap and after any spaces
            # that follow it.
            set_from = line["begin"]
            if beside and index == 0:
                expect(line["begin"] == 0 and line["end"] >= capital, f"{here}: the line runs from {line['begin']} to "
                       f"{line['end']}, and the block's capital is its first {capital} characters")
                set_from = capital
                while set_from < line["end"] and characters[set_from] in b" \t\r":
                    set_from += 1
            expect(line["beside"] == max(beside - index, 0), f"{here}: bn-pages reports {line['beside']} lines beside "
                   f"the capital from this line down, and the capital stands beside {beside}")
            expect(not characters[at:line["begin"]].strip(b" \t\r\n"), f"{here}: bn-pages skips text before the line")
            expect(line["text"] == characters[line["begin"]:line["end"]], f"{here}: bn-pages prints the line's text "
                   f"as {line['text']!r}")
            if width_of is None:
                check_indent(here, line, block, capital if beside and index == 0 else at, set_from, index == 0)
            at = line["end"]
            # The line is as wide as the sum of its characters, each in its own
            # style. A tab counts as a space.
            width = 0
            for offset in range(set_from, line["end"]):
                style = block["styles"][offset]
                width += 18 + 4 * style if characters[offset] in b" \t\r" else character_width(characters[offset], style)
            if width_of is not None:
                width = width_of(block, line)
                width = line["width"] if width is None else width
            expect(line["width"] == width and not line["hyphen"], f"{here}: the line is {line['width']} wide, and its "
                   f"characters add up to {width}")
            # A line beside a drop cap may be as wide as the later lines, less
            # the width of the drop cap. The first line loses its indent.
            most = block["first"] if index == 0 and "indent" in block["style"] else block["rest"]
            most = block["rest"] - narrower if index < beside else most
            several = len(characters[set_from:line["end"]].decode(errors="replace")) > 1
            expect(width + line["indent"] <= most or not several, f"{here}: the line is {width} wide and "
                   f"{line['indent']} in, in a block whose lines may be at most {most}")
            # If the block has fewer lines than its drop cap needs, its last
            # line is also as high as the missing lines.
            high = block["line"] * (beside - index if index == len(lines) - 1 and index < beside else 1)
            high = lone[line["begin"]] if alone[index] else high
            expect(line["height"] == min(high, 65535), f"{here}: the line is {line['height']} high, and the block's "
                   f"lines are {block['line']} high")
            expect(line["picture"] == alone[index], f"{here}: bn-pages marks wrongly whether the line is a picture "
                   "that stands on a line of its own")
            expect(line["gap"] == (block["gap"] if index == 0 else 0), f"{here}: the space above the line is "
                   f"{line['gap']}")
            # A line in a row laid out side by side is in its cell. The page
            # chooser counts the whole row as one line, so only the row's first
            # line has the flags for a line that is kept or starts a page.
            expect(line["cell"] == block.get("cell", (0, 0)), f"{here}: bn-pages places the line in a cell at "
                   f"{line['cell']}, and the script's rows place it at {block.get('cell')}")
            in_row = "cell" in block and not (index == 0 and block["row"]["first"] == number)
            expect(line["row"] == in_row, f"{here}: bn-pages marks wrongly whether the line counts as one with the "
                   "row's first")
            # If a cell would cut a word, bn-pages must lay out the row in
            # order.
            expect("cell" not in block or block["rest"] >= block["page_rest"] or
                   not cuts_a_word(characters, line["end"]), f"{here}: the line cuts a word in a cell of a row laid "
                   "out side by side")
            # These lines are also kept with the previous line:
            #
            #   - the lines beside a drop cap, after the first;
            #   - the second line and the last line of a heading;
            #   - the second line of a block that is kept with the previous
            #     block;
            #   - a picture that has a line to itself, below a caption of one
            #     line;
            #   - the line of text after such a picture;
            #   - the last line of a block that has such a picture;
            #   - the first line of a later block of a table's row, if that line
            #     is such a picture, or if the block is a picture and begins
            #     with it.
            #
            # If a block continues the previous block or continues in the next,
            # these rules apply to the whole paragraph.
            carries, carried_on, final = block.get("carries", False), block.get("carried_on", False), \
                index == len(lines) - 1
            picture_block = (block["kind"] == 4 and block["pictures"] and block["pictures"][0][2] == 0
                             and not block["picture_beside"])
            later_in_row = starts_of(block) is not None and starts_of(block)[0] != 0
            end_kept = final and not carried_on and (block["heading"] or bool(lone))
            second_kept = index == 1 and not carries and (block["heading"] or block["kept"] or alone[1])
            kept = (block["kept"] or (carries and end_kept)
                    or ((alone[0] or picture_block) and later_in_row) if index == 0 else
                    block["together"] or index < beside or second_kept or end_kept
                    or (alone[index - 1] and not alone[index]))
            expect(line["keep"] == (not in_row and kept), f"{here}: bn-pages marks wrongly whether the line is kept")
            expect(line["starts"] == (not in_row and index == 0 and block["starts"]), f"{here}: bn-pages marks "
                   "wrongly whether the line starts a page")
            # bn-pages marks a line as last if it ends its paragraph, or if the
            # text has a line end after it. It also marks a line with a next
            # line in its block if either of the two is a picture that has a
            # line to itself. A block that continues in the next block does not
            # end its paragraph.
            asked = b"\n" in characters[line["end"]:len(characters) if final else lines[index + 1]["begin"]]
            forced = not final and (alone[index] or alone[index + 1])
            expect(line["last"] == ((final and not carried_on) or asked or forced), f"{here}: bn-pages marks wrongly "
                   "whether the line is the last of its paragraph")
        expect(not characters[at:].strip(b" \t\r\n"), f"{where}: bn-pages skips text after the block's last line")
        every += lines
    return every


# ---- Rows of tables, as the page chooser sees them ----

TALLEST = 65535  # The height of the highest page that bn-pages accepts.
MOST_LINES = 128  # As many lines as a page of the book viewer holds (PageFinder::kMostLines).


def row_height(records: list[dict], blocks: list[dict], high=lambda line: line["height"]) -> int:
    """Returns the height of a row laid out side by side, which is the height of
    its highest cell. The blocks of a cell are one below another, with each
    block's space above it, except above the cell's first. `high` returns the
    height of a line."""
    row = blocks[records[0]["block"]]["row"]
    columns = max(table_of(blocks, row["table"]), 1)  # A cell past the last column is in the last column.
    highest = cell = 0
    column = block = None
    for line in records:
        top = cell
        if line["block"] != block:
            block = line["block"]
            now = min(table_place(blocks[block])[3], columns - 1)
            cell_first = block == row["first"] or now != column
            if cell_first:
                column = now
                top = 0
            else:
                top = cell + line["gap"]
        cell = top + high(line)
        highest = max(highest, cell)
    return highest


def units_of(lines: list[dict], blocks: list[dict]) -> list[dict]:
    """Returns the chapter's lines as the page chooser counts them, each with
    the lines that it has on a page. A row laid out side by side counts as one
    line. It is as high as its highest cell, and has the space and the flags of
    its first line."""
    units: list[dict] = []
    for line in lines:
        if line["row"]:
            units[-1]["records"].append(line)
        else:
            units.append({"records": [line]})
    for unit in units:
        first = unit["records"][0]
        unit.update(block=first["block"], begin=first["begin"], gap=first["gap"], keep=first["keep"],
                    starts=first["starts"], height=first["height"], last_block=first["block"])
        if first["cell"] != (0, 0):
            unit["height"] = held(row_height(unit["records"], blocks), 1, 65535)
            unit["last_block"] = blocks[first["block"]]["row"]["last"]
    return units


def settled(tool: str, bundle: Path, number: int, chapter: dict, printed: list, width: int, height: int,
            what: str, limits: tuple = LIMITS, counts: list | None = None, most: int = MOST_LINES) -> list[dict]:
    """Returns the chapter's blocks, with each row laid out as bn-pages laid it
    out, and checks the rows that the made-up rules allow side by side but that
    bn-pages laid out in order.

    Such a row must have a word too wide for its cell, be higher than the page,
    or have more than `most` lines. To check the last two, the function has
    bn-pages lay out the chapter on the highest page, with the most lines, where
    the row is side by side with the same text in each line. It then gives each
    line the height that it has on this page.

    `counts` receives the number of rows that have a word too wide for their
    cell.
    """
    blocks = blocks_of(chapter, width, height, limits=limits)
    rows = {block["row"]["first"]: block["row"] for block in blocks if "row" in block and block["row"]["side"]}
    in_order = frozenset(first for first in rows if printed[first][1][0]["cell"] == (0, 0))
    if not in_order:
        return blocks
    # The rows with a word wider than the narrowest line of its cell, if the
    # block's lines are wider on the page.
    long_words = frozenset(first for first in in_order if any(
        block["rest"] < block["page_rest"] and max(stretches(block)) > min(block["first"], block["rest"])
        for block in blocks[first:rows[first]["last"] + 1]))
    if counts is not None:
        counts.append(len(long_words))
    tall_printed = lines_printed(tool, bundle, number, ["--width", width, "--height", TALLEST, "--most-lines", TALLEST,
                                                       *spacing(limits)])
    tall_blocks = blocks_of(chapter, width, TALLEST, limits=limits)
    too_tall = frozenset(first for first in in_order if tall_printed[first][1][0]["cell"] == (0, 0))
    for first in sorted(too_tall - long_words):
        # bn-pages lays out this row in order even on the highest page, so the
        # function computes the least number of lines. The characters of a
        # block, without spaces, fill at least this many lines as wide as the
        # cell, or as the widest word if that is wider. Each picture with a line
        # to itself adds one.
        row = rows[first]
        high = least_lines = 0
        for number_in_row in range(row["first"], row["last"] + 1):
            block = tall_blocks[number_in_row]
            characters = block["characters"]
            lone = blocks[number_in_row]["lone"]
            set_width = sum(character_width(byte, style)
                            for at, (byte, style) in enumerate(zip(characters, block["styles"]))
                            if byte not in b" \t\r\n" and at not in lone)
            widest = max([sum(character_width(byte, 3) for byte in word) for word in characters.split()] or [0])
            lines = -(-set_width // max(block["cell"][1], widest, 1))
            least_lines += lines + len(lone)
            high = max(high, lines * blocks[number_in_row]["line"] + sum(lone.values()))
        expect(high > height or least_lines > most,
               f"{what}: bn-pages lays out the row from block {first} in order, and side by side it is at least "
               f"{high} high on a page of {height}, in at least {least_lines} lines")
    tall_blocks = blocks_of(chapter, width, TALLEST, too_tall, limits)
    tall = check_lines(f"{what} on a page as high as there may be", tall_printed, tall_blocks)
    for first in sorted(in_order - too_tall - long_words):
        row = rows[first]
        records = [line for line in tall if row["first"] <= line["block"] <= row["last"]]
        high = row_height(records, tall_blocks, lambda line: blocks[line["block"]]["lone"][line["begin"]]
                          if line["picture"] else blocks[line["block"]]["line"])
        expect(high > height or len(records) > most,
               f"{what}: bn-pages lays out the row from block {first} in order, and side by side it is {high} high "
               f"on a page of {height}, in {len(records)} lines")
    return blocks_of(chapter, width, height, in_order, limits)


# ---- Pages, chosen by adding heights up over the whole chapter ----

def height_of(lines: list[dict], first: int, end: int) -> int:
    """Returns the height of the lines from `first` up to `end` on a page that
    begins with `first`."""
    height = lines[first]["height"] + (lines[first]["gap"] if lines[first]["starts"] else 0)
    return height + sum(line["gap"] + line["height"] for line in lines[first + 1:end])


def may_begin(line: dict) -> bool:
    return line["starts"] or not line["keep"]


def refused(lines: list[dict], first: int, page: int, most: int | None = None) -> int:
    """Returns the first line that does not fit on a page that begins with
    `first` and holds at most `most` lines. Each line of each cell counts as
    one."""
    end = first + 1
    while end < len(lines) and not lines[end]["starts"] and height_of(lines, first, end + 1) <= page and (
            most is None or len(records_of(lines, first, end + 1)) <= most):
        end += 1
    return end


def down(lines: list[dict], first: int, page: int, most: int | None = None) -> int:
    """Returns where a page that begins with `first` and holds at most `most`
    lines ends: before the first line that does not fit, or before the lines
    above it that are kept with it."""
    end = refused(lines, first, page, most)
    if end < len(lines) and not lines[end]["starts"] and lines[end]["keep"]:
        for place in range(end - 1, first, -1):
            if not lines[place]["keep"]:
                return place
    return end


def up(lines: list[dict], end: int, page: int) -> int:
    """Returns where a page that ends before `end` begins."""
    highest = end - 1
    while highest > 0 and not lines[highest]["starts"] and height_of(lines, highest - 1, end) <= page:
        highest -= 1
    for place in range(highest, end):
        if may_begin(lines[place]):
            return place
    return highest


def holding(lines: list[dict], asked: int, page: int) -> int:
    """Returns where the page that shows the line `asked` begins."""
    place = asked
    while True:
        if place != asked and height_of(lines, place, asked + 1) > page:
            return asked
        if may_begin(lines[place]) or place == 0:
            return place
        place -= 1


def named(lines: list[dict], index: int) -> str:
    return "end" if index == len(lines) else f"{lines[index]['block']}+{lines[index]['begin']}"


def records_of(units: list[dict], first: int, end: int) -> list[dict]:
    return [line for unit in units[first:end] for line in unit["records"]]


def same_page(what: str, got: dict | None, units: list[dict], first: int, end: int, way: str, chapter: int) -> None:
    expect(got is not None, f"{what}: bn-pages prints no page")
    records = records_of(units, first, end)
    want = (chapter, named(units, first), named(units, end), len(records), height_of(units, first, end), way)
    expect((got["chapter"], got["from"], got["to"], got["lines"], got["height"], got["way"]) == want,
           f"{what}: bn-pages prints a page from {got['from']} to {got['to']}, {got['lines']} lines, {got['height']} "
           f"high, filled {got['way']}; the script computes {want[1:]}")
    expect(got["text"] == records, f"{what}: the page's lines differ from the chapter's")


def above(units: list[dict], block: int, into: int) -> int:
    """Returns how many of the lines that units_of() returns begin before a
    place. They include a row that holds the place, unless the row begins at the
    place."""
    return sum(1 for unit in units if (unit["block"], unit["begin"]) < (block, into))


def unit_holding(units: list[dict], block: int, into: int) -> int:
    """Returns the index of the line that holds a place, among those that
    units_of() returns. This is the row that holds the place's block, or the
    block's last line that begins at or before the place, or else the block's
    first line."""
    for index, unit in enumerate(units):
        if unit["block"] < block <= unit["last_block"]:
            return index
    found = [index for index, unit in enumerate(units) if unit["block"] == block]
    return max([index for index in found if units[index]["begin"] <= into] or found[:1])


def check_pages(tool: str, bundle: Path, number: int, chapter: dict, units: list[dict], blocks: list[dict],
                geometry: list, page: int, seed: int, many: int) -> int:
    """Checks every page going down from the first line, and pages reached in
    the other ways. Starts those from the first line, the last line, and up to
    `many` random lines, and from up to six saved places and six ids. Returns
    the number of pages that it checked."""
    what = f"chapter {number}" + (f" with {' '.join(str(word) for word in geometry)}" if geometry else "")
    rng = random.Random(seed)
    lines = records_of(units, 0, len(units))
    unit_of = [index for index, unit in enumerate(units) for _ in unit["records"]]

    # Down from the first line.
    ran = run(tool, "walk", bundle, number, "--pages", *geometry)
    expect(ran.returncode == 0, f"{what}: bn-pages walk exited with {ran.returncode}: {ran.stderr.decode()!r}")
    printed = [line.decode().split(" ") for line in ran.stdout.split(b"\n") if line.startswith(b"page ")]
    first = 0
    pages = []
    while first < len(units):
        end = down(units, first, page)
        pages.append((first, end))
        first = end
    expect(len(printed) == len(pages), f"{what}: bn-pages walk prints {len(printed)} pages, and the script "
           f"computes {len(pages)}")
    for words, (first, end) in zip(printed, pages):
        count = len(records_of(units, first, end))
        expect(words[2:] == [str(number), "from", named(units, first), "lines", str(count), "height",
                             str(height_of(units, first, end))],
               f"{what}: bn-pages walk prints the page {' '.join(words)}, and the script computes one from "
               f"{named(units, first)}, {count} lines, {height_of(units, first, end)} high")
    said = ran.stdout.decode()
    expect(f"chapters 1, pages {len(pages)}, lines {len(lines)}, blocks {len(blocks)}, " in said,
           f"{what}: bn-pages walk prints a different summary: {said[-300:]!r}")
    checked = len(pages)

    # The page that begins with a line, the page above it, and the page that
    # shows a place in the line. A page cannot divide a row, so for a line in a
    # row the first page begins with the row. The page above ends with the row,
    # unless the line begins it.
    some = sorted({0, len(lines) - 1} | {rng.randrange(len(lines)) for _ in range(many)})
    for asked in some:
        at = (lines[asked]["block"], lines[asked]["begin"])
        holds = unit_of[asked]
        got = page_printed(run(tool, "forward", bundle, number, *at, *geometry), f"{what}: forward {at}")
        same_page(f"{what}: forward from {at}", got, units, holds, down(units, holds, page), "down", number)
        got = page_printed(run(tool, "back", bundle, number, *at, *geometry), f"{what}: back {at}")
        end = above(units, *at)
        if end == 0:
            expect(got is None or got["chapter"] < number, f"{what}: bn-pages prints a page of this chapter above its "
                   "first line")
        else:
            began = up(units, end, page)
            if units[began]["starts"]:
                same_page(f"{what}: back from {at}", got, units, began, down(units, began, page), "down", number)
            else:
                same_page(f"{what}: back from {at}", got, units, began, end, "up", number)
        # A place partway into the line, as a block and characters, and as a
        # number of characters from the start of the chapter.
        into = lines[asked]["begin"] + rng.randrange(max(lines[asked]["end"] - lines[asked]["begin"], 1))
        began = holding(units, holds, page)
        got = page_printed(run(tool, "page", bundle, number, "block", at[0], into, *geometry), f"{what}: page")
        same_page(f"{what}: entered at block {at[0]}, {into}", got, units, began, down(units, began, page), "down",
                  number)
        got = page_printed(run(tool, "page", bundle, number, "characters", blocks[at[0]]["before"] + into, *geometry),
                           f"{what}: page")
        same_page(f"{what}: entered at character {blocks[at[0]]['before'] + into}", got, units, began,
                  down(units, began, page), "down", number)
        checked += 4
    began = up(units, len(units), page)
    got = page_printed(run(tool, "back", bundle, number, "end", *geometry), f"{what}: back end")
    same_page(f"{what}: back from the end", got, units, began,
              down(units, began, page) if units[began]["starts"] else len(units),
              "down" if units[began]["starts"] else "up", number)
    # The place after the chapter's last character must show the same page as
    # going back from the end.
    total = blocks[-1]["before"] + blocks[-1]["count"]
    got = page_printed(run(tool, "page", bundle, number, "characters", total, *geometry), f"{what}: page at the end")
    same_page(f"{what}: entered at its end", got, units, began,
              down(units, began, page) if units[began]["starts"] else len(units),
              "down" if units[began]["starts"] else "up", number)
    got = page_printed(run(tool, "page", bundle, number, "start", *geometry), f"{what}: page start")
    same_page(f"{what}: entered at its start", got, units, 0, down(units, 0, page), "down", number)

    # Saved places: a position in the source, and a number of characters into
    # the last block that begins at or before it. Then ids.
    for _ in range(min(many, 6)):
        block = rng.randrange(len(blocks))
        source = blocks[block]["source"]
        last = max(index for index, other in enumerate(blocks) if other["source"] <= source)
        into = rng.randrange(blocks[last]["count"])
        began = holding(units, unit_holding(units, last, into), page)
        got = page_printed(run(tool, "page", bundle, number, "source", source, into, *geometry), f"{what}: page source")
        same_page(f"{what}: entered at {into} of the block that began at {source} in the source", got, units, began,
                  down(units, began, page), "down", number)
        checked += 1
    ids = [(name, block, into) for block, made in enumerate(blocks) for name, into in made["ids"]]
    for name, block, into in rng.sample(ids, min(len(ids), min(many, 6))):
        began = holding(units, unit_holding(units, block, into), page)
        got = page_printed(run(tool, "page", bundle, number, "id", name.decode(), *geometry), f"{what}: page id")
        same_page(f"{what}: entered at the id {name[:30]!r}", got, units, began, down(units, began, page), "down",
                  number)
        checked += 1
    return checked + 2


def check_full_pages(tool: str, bundle: Path, chapters: dict[int, dict]) -> None:
    """Checks the pages of each chapter on a page so high that more lines fit on
    it than a page of the book viewer holds. bn-pages must end such a page where
    the viewer does, and report it. `bn-pages figures` must fill the page,
    because it has room for every line."""
    width, height = 1760, 4000
    geometry = ["--height", height, *spacing(LIMITS)]
    full = 0
    whole_pages = whole_lines = 0
    for number, chapter in chapters.items():
        what = f"chapter {number} on a page {height} high"
        printed = lines_printed(tool, bundle, number, geometry)
        blocks = settled(tool, bundle, number, chapter, printed, width, height, what)
        units = units_of(check_lines(what, printed, blocks), blocks)
        ran = run(tool, "walk", bundle, number, "--pages", *geometry)
        expect(ran.returncode == 0, f"{what}: bn-pages walk exited with {ran.returncode}: {ran.stderr.decode()!r}")
        pages = [line.decode().split(" ") for line in ran.stdout.split(b"\n") if line.startswith(b"page ")]
        first = 0
        for words in pages:
            end = down(units, first, height, MOST_LINES)
            count = len(records_of(units, first, end))
            expect(words[4:7] == [named(units, first), "lines", str(count)], f"{what}: bn-pages walk prints the page "
                   f"{' '.join(words)}, and the script computes one from {named(units, first)}, {count} lines")
            # A page is cut short if only the limit on the number of lines keeps
            # the next line off it. Without the limit, the page may still end at
            # the same line, because lines that are kept together go to the next
            # page together.
            cut_short = refused(units, first, height, MOST_LINES) < refused(units, first, height)
            ran = run(tool, "forward", bundle, number, units[first]["block"], units[first]["begin"], *geometry)
            said = ran.stdout.split(b"\n")[0].endswith(b" cut-short")
            expect(said == cut_short, f"{what}: the page from {named(units, first)} has {count} lines, and bn-pages says "
                   f"that it was {'' if said else 'not '}cut short")
            full += cut_short
            first = end
        expect(first == len(units), f"{what}: bn-pages walk prints {len(pages)} pages, which end at {named(units, first)}")
        # `bn-pages figures` lays out side by side even the rows that have more
        # lines than a page of the viewer holds.
        room = height + 1
        printed = lines_printed(tool, bundle, number, [*geometry, "--most-lines", room])
        blocks = settled(tool, bundle, number, chapter, printed, width, height, what, most=room)
        units = units_of(check_lines(what, printed, blocks), blocks)
        first = 0
        while first < len(units):
            end = down(units, first, height)
            whole_pages += 1
            whole_lines += len(records_of(units, first, end))
            first = end
    expect(full >= 4, f"only {full} pages have more than {MOST_LINES} lines on a page {height} high")
    ran = run(tool, "figures", bundle, *geometry)
    expect(f"\ndown: pages {whole_pages}, lines {whole_lines}, " in ran.stdout.decode(), f"bn-pages figures on a page "
           f"{height} high: {ran.stdout.decode()!r}, and the script computes {whole_pages} pages of {whole_lines} lines")


def ways_through(units: list[dict], page: int) -> list[tuple[int, int]]:
    """Returns the number of pages and lines of a chapter for each of the three
    ways that `bn-pages figures` goes through it:

      - down from the first line, each page beginning where the previous page
        ended;
      - up from the end, each page being the one above the previous page;
      - by place, each page being the one that shows the line at which the
        previous page ended.
    """
    counts = [[0, 0], [0, 0], [0, 0]]
    count = lambda first, end: len(records_of(units, first, end))  # noqa: E731
    first = 0
    while first < len(units):
        end = down(units, first, page)
        counts[0][0] += 1
        counts[0][1] += count(first, end)
        first = end
    end = len(units)
    while end > 0:
        began = up(units, end, page)
        counts[1][0] += 1
        counts[1][1] += count(began, down(units, began, page) if units[began]["starts"] else end)
        end = began
    asked = 0
    while asked < len(units):
        began = holding(units, asked, page)
        end = down(units, began, page)
        counts[2][0] += 1
        counts[2][1] += count(began, end)
        asked = end
    return [(pages, set_lines) for pages, set_lines in counts]


def with_tables(chapter: dict, seed: int) -> dict:
    """Returns the chapter with some runs of its blocks as the cells of tables.
    The rows have up to four columns. Some cells span two columns, some have two
    blocks, and some blocks are in a table inside a cell."""
    rng = random.Random(seed)
    things = chapter["things"]
    starts = [index for index, thing in enumerate(things) if thing[0] == "block"]
    table = at = 0
    while at < len(starts):
        if rng.random() < 0.6:
            at += 1
            continue
        rows = 1 + rng.randrange(4)
        columns = 1 + rng.randrange(4)
        for row in range(rows):
            column = 0
            while column < columns and at < len(starts):
                span = 2 if rng.random() < 0.2 else 1
                for _ in range(2 if rng.random() < 0.25 else 1):
                    if at == len(starts):
                        break
                    thing = things[starts[at]]
                    style = dict(thing[4])
                    depth = 2 if rng.random() < 0.06 else 1
                    style["table"] = ((table, row, column, 1, span, 0, depth), False)
                    things[starts[at]] = thing[:4] + (style,)
                    at += 1
                column += span
        table += 1
    return chapter


def with_capitals(chapter: dict, seed: int) -> dict:
    """Returns the chapter with some drop caps large enough to be dropped. If a
    block's record states a drop cap and a style item comes before its text, the
    item usually gets a size that the made-up rules drop."""
    rng = random.Random(seed)
    things = chapter["things"]
    for index in range(len(things) - 1):
        thing, after = things[index], things[index + 1]
        if (thing[0] == "block" and "breaking" in thing[4] and (thing[4]["breaking"][0][0] >> 8) & 3 and
                after[0] == "style" and rng.random() < 0.8):
            things[index + 1] = after[:6] + (rng.choice([1800, 2500, 4000, 4001, 6000]), after[7])
    # Puts a picture at the start of some of those blocks. Some pictures have no
    # size, and the sizes that the book declares make others a small picture in
    # its line, a drop cap beside two or three lines, or a picture too wide for
    # a drop cap.
    index = 0
    while index < len(things) - 1:
        thing, after = things[index], things[index + 1]
        index += 1
        if (thing[0] == "block" and "breaking" in thing[4] and (thing[4]["breaking"][0][0] >> 8) & 3 and
                after[0] in ("style", "text") and rng.random() < 0.3):
            number = rng.randrange(40)
            if number % 3 != 0:
                chapter["sizes"].setdefault(number, (100 + number, 200 + number))
            nothing = (0, 0, 0)
            width = rng.choice([nothing, nothing, (0, rng.randrange(2000), 0), segment_tool.length(rng)])
            height = rng.choice([nothing, nothing, (rng.randrange(400), 0, 0), segment_tool.length(rng)])
            things.insert(index, ("picture", number, 1, width, height, b"A"))
    return chapter


def with_listings(chapter: dict, seed: int) -> dict:
    """Returns the chapter with about half of its blocks keeping their white
    space as written. In those blocks, some of the spaces become line ends, with
    spaces and tabs after them."""
    rng = random.Random(seed)
    things = chapter["things"]
    kept = False
    room = 0
    for index, thing in enumerate(things):
        if thing[0] == "block":
            kept = rng.random() < 0.5
            room = 400  # How many characters the loop may still add to this block, far fewer than a block can hold.
            if kept:
                style = dict(thing[4])
                (breaking,), own = style.get("breaking", ((0,), True))
                style["breaking"] = ((breaking | AS_WRITTEN,), own)
                things[index] = thing[:4] + (style,)
        elif thing[0] == "text" and kept:
            words = thing[1].split(b" ")
            text = words[0]
            for word in words[1:]:
                between = b" "
                if room > 0 and rng.random() < 0.2:
                    between = b"\n" + b" " * rng.randrange(24) + b"\t" * rng.choice([0, 0, 0, 1, 2])
                    room -= len(between)
                text += between + word
            things[index] = (thing[0], text) + thing[2:]
    return chapter


# ---- A chapter with known lines and pages ----

def plain(kind: int, source: int, text: bytes, style: dict | None = None) -> list[tuple]:
    return [("block", kind, 2 if kind == 2 else 0, source, style or {}), ("text", text), ("end",)]


def particular_chapter() -> dict:
    """Returns a chapter whose lines and pages check_particular() knows."""
    things: list[tuple] = []
    # Words of one width. A lowercase letter is 36 wide and a space 18, so a
    # word of four letters and the space before it are 162.
    even = b" ".join([b"abcd"] * 400)
    things += plain(1, 10, even)
    things += plain(1, 20, even, {"left": ((0, 320, 0), True), "right": ((64, 0, 640), False)})
    things += plain(1, 30, even, {"indent": ((200, 0, 0), True)})
    # A heading, which is kept with the next block; a block whose lines are kept
    # together; and a page break that the book requests.
    things += plain(2, 40, b"A heading that is kept with the next", {"breaking": ((2,), True)})
    things += plain(1, 50, even)
    things += plain(1, 60, b" ".join([b"kept"] * 300), {"breaking": ((4,), False), "before": ((0, 320, 0), True),
                                                        "after": ((0, 160, 0), True)})
    things += plain(1, 70, b"After a space that both blocks asked for.", {"before": ((64, 0, 0), False)})
    things += plain(1, 80, b"A new page begins here.", {"breaking": ((1,), True), "before": ((0, 800, 0), True)})
    # A rule; a picture whose size is known and wider than the page; a picture
    # with only a declared size; a picture without either; a picture that is
    # higher than the page; and an inline picture.
    things += [("block", 5, 0, 90, {}), ("end",)]
    things += [("block", 4, 0, 100, {}), ("picture", 7, 0, (0, 0, 0), (0, 0, 0), b"a wide picture"), ("end",)]
    things += [("block", 4, 0, 110, {}), ("picture", 8, 0, (0, 0, 0), (0, 2400, 0), b"declared"), ("end",)]
    things += [("block", 4, 0, 120, {}), ("picture", 65535, 0, (0, 0, 0), (0, 0, 0), b""), ("end",)]
    things += [("block", 4, 0, 125, {}), ("picture", 9, 0, (0, 0, 0), (0, 0, 0), b"too tall"), ("end",)]
    things += [("block", 1, 0, 130, {}), ("text", b"Words, then "), ("picture", 7, 1, (0, 0, 0), (0, 0, 0), b""),
               ("text", b" and words again, "), ("style", 1, 0, 0, False, 0, 1000, 0), ("text", b"bold, "),
               ("style", 3, 0, 0, False, 0, 1000, 0), ("text", b"bold and italic, "),
               ("style", 2, 0, 0, False, 0, 1000, 0), ("text", b"italic."), ("end",)]
    # Text with line ends, and a block with only spaces.
    things += plain(1, 140, b"one line\nand another\n\nafter an empty one")
    things += plain(1, 150, b"   ")
    # Larger and smaller text, and lines that are further apart.
    things += plain(1, 160, even[:900], {"size": ((1500,), True)})
    things += plain(1, 170, even[:900], {"size": ((750,), False), "line": ((2000, 0, 0, 0), True)})
    things += plain(1, 180, even[:900], {"line": ((0, 0, 256, 0), True)})
    # A block that is a picture, with text before the picture. Its lines are as
    # high as text.
    things += [("block", 4, 0, 185, {}), ("text", b"A caption first: "),
               ("picture", 7, 0, (0, 0, 0), (0, 0, 0), b"then the picture"), ("end",)]
    # Larger text with margins of one em and two em. The format stores them in
    # the reader's text size, not the block's.
    things += plain(1, 187, even[:900], {"size": ((1500,), True), "left": ((64, 0, 0), True),
                                         "right": ((128, 0, 0), False)})
    # A drop cap at five times the block's size. A W is 54 wide, so the three
    # lines beside it are 3 * 54 + 16 = 178 narrower, and hold nine words
    # instead of ten.
    dropped = {"breaking": ((256,), True)}
    things += [("block", 1, 0, 188, dropped), ("style", 0, 0, 0, False, 0, 5000, 0), ("text", b"W"),
               ("style", 0, 0, 0, False, 0, 1000, 0), ("text", even[:1600]), ("end",)]
    # A quotation mark and a letter at twice the size, in a block of one line.
    # The line is as high as the two lines that the drop cap needs.
    things += [("block", 1, 0, 189, {"breaking": ((512,), True)}), ("style", 2, 0, 0, False, 0, 2000, 0),
               ("text", "\u201cA".encode()), ("style", 0, 0, 0, False, 0, 1000, 0), ("text", b"bcd abcd, said."), ("end",)]
    # A letter that is too small to be dropped, so it stays in its line, in
    # bold. The record states two characters, but the style changes after the
    # first.
    things += [("block", 1, 0, 189, {"breaking": ((512,), True)}), ("style", 1, 0, 0, False, 0, 1500, 0),
               ("text", b"W"), ("style", 0, 0, 0, False, 0, 1000, 0), ("text", even[:900]), ("end",)]
    # The same, but large enough to be dropped. Only the character before the
    # style change is the drop cap. The two lines beside it are 2 * 54 + 16 =
    # 124 narrower.
    things += [("block", 1, 0, 189, {"breaking": ((512,), True)}), ("style", 0, 0, 0, False, 0, 3000, 0),
               ("text", b"W"), ("style", 0, 0, 0, False, 0, 1000, 0), ("text", even[:900]), ("end",)]
    # List items with markers other than decimal digits, and with numbers that
    # the styles write in a special way or cannot write.
    for kind, number in ((8, 1994), (9, 3888), (7, 27), (6, 0), (5, 7), (9, 4000), (2, 1), (3, 9)):
        things += plain(3, 189, b"An item.", {"marker": ((kind, number), False)})
    # An item with the markers of its outer items, one of which is `none` and is
    # left out; and an item whose own marker is `none`, inside another item.
    things += plain(3, 189, b"A nested item.", {"marker": ((2, 1, 4, 3, 0, 320, 0, 0, 7, 0, 0, 0, 8, 12, 0, 640, 0),
                                                           False)})
    things += plain(3, 189, b"An item.", {"marker": ((0, 1, 1, 2, 64, 0, 0), True)})
    # Blocks that the book centers, with a width of 75% and 50% of the page, and
    # `auto` for both side margins (bit 0x40 of `breaking`).
    for share in (4800, 3200):
        things += plain(1, 189, even[:900], {"breaking": ((64,), True), "width": ((0, 0, share), True)})
    # A picture that is a drop cap. Picture 11 is 40 pixels wide and high, two
    # and a half times a book's text size, so two lines are beside it. It is as
    # high as both lines, which is 40 pixels, and as wide, which is 160
    # quarters. With the 16 before the text, the lines are 176 narrower and hold
    # nine words.
    nothing = (0, 0, 0)
    things += [("block", 1, 0, 189, dropped), ("picture", 11, 1, nothing, nothing, b"A"), ("text", even[:1600]),
               ("end",)]
    # The same in a block that is a picture. Its lines are as high as text.
    things += [("block", 4, 0, 189, dropped), ("picture", 11, 1, nothing, nothing, b"A"), ("text", even[:1600]),
               ("end",)]
    # The same, declared 5 em high. Three lines are beside it, so it is 60
    # pixels high and wide, and the lines are 256 narrower.
    things += [("block", 1, 0, 189, dropped), ("picture", 11, 1, nothing, (320, 0, 0), b"A"), ("text", even[:1600]),
               ("end",)]
    # Pictures that are not dropped: a picture declared 16 pixels wide, which
    # stays in its line; picture 7, which is too wide for a drop cap; a picture
    # without a recorded size; and a picture in a block whose record states no
    # drop cap.
    things += [("block", 1, 0, 189, dropped), ("picture", 11, 1, (0, 128, 0), nothing, b"A"), ("text", even[:900]),
               ("end",)]
    things += [("block", 1, 0, 189, dropped), ("picture", 7, 1, nothing, nothing, b"A"), ("text", even[:900]), ("end",)]
    things += [("block", 1, 0, 189, dropped), ("picture", 12, 1, nothing, nothing, b"A"), ("text", even[:900]),
               ("end",)]
    things += [("block", 1, 0, 189, {}), ("picture", 11, 1, nothing, nothing, b"A"), ("text", even[:900]), ("end",)]
    # A block that is a picture, whose record states a drop cap, but whose
    # picture is too wide for one. Its first line is as high as the picture.
    things += [("block", 4, 0, 189, dropped), ("picture", 7, 0, nothing, nothing, b"wide"), ("end",)]
    # Two small inline pictures. Then nine large ones, of which the ninth stays
    # in a line of text.
    things += [("block", 1, 0, 189, {}), ("text", b"Small pictures "), ("picture", 13, 1, nothing, nothing, b"x"),
               ("text", b" in "), ("picture", 14, 1, nothing, nothing, b"y"), ("text", b" a line."), ("end",)]
    things += [("block", 1, 0, 189, {})]
    for _ in range(9):
        things += [("text", b"Nine "), ("picture", 7, 1, nothing, nothing, b""), ("text", b" ")]
    things += [("text", b"large."), ("end",)]
    # Three paragraphs of one line, each kept with the previous block by its own
    # record. Then a block kept with the next block, whose record also keeps it
    # with the previous one.
    for at in range(3):
        things += plain(1, 189, b"Kept with the line before.", {"breaking": ((0x800,), at == 1)})
    things += plain(1, 189, b"Kept with what follows.", {"breaking": ((2,), True)})
    things += plain(1, 189, b"Kept with what is before.", {"breaking": ((0x800,), True)})
    # A block that keeps its white space as written. It has lines that begin
    # with spaces or a tab, a line with only spaces, a line whose spaces are
    # wider than half the line, and a line whose word leaves too little room for
    # its spaces.
    things += plain(1, 189, b"  if a:\n    b = 1\n\tc = 2\n    \n" + b" " * 60 + b"d\n" + b" " * 12 + b"abcd" * 11 +
                    b"\ne", {"breaking": ((AS_WRITTEN,), True)})
    things += [("id", b"the-last-block")]
    things += plain(1, 190, b"The last block.")
    return {"state": "whole", "reason": 0, "source_bytes": 500, "languages": [], "sizes": {7: (2000, 1000),
                                                                                           9: (100, 5000),
                                                                                           11: (40, 40),
                                                                                           13: (14, 14),
                                                                                           14: (10, 28)},
            "things": things}


def check_particular(lines: list[dict], blocks: list[dict]) -> None:
    by_block = lambda number: [line for line in lines if line["block"] == number]  # noqa: E731
    # 1,760 quarters hold ten words and nine spaces (1,602), but not eleven
    # words.
    expect([len(line["text"].split()) for line in by_block(0)[:-1]] == [10] * 39, "bn-pages does not set ten words of "
           "one width to a line")
    # The margins are 40 pixels, and an em plus a tenth of the page: 160 and 240
    # quarters.
    expect(blocks[1]["rest"] == 1360 and all(len(line["text"].split()) == 8 for line in by_block(1)[:-1]),
           f"a block with margins has lines {blocks[1]['rest']} wide")
    # With an indent of 200 quarters, the first line holds nine words.
    expect(len(by_block(2)[0]["text"].split()) == 9 and blocks[2]["first"] == 1560 and
           all(len(line["text"].split()) == 10 for line in by_block(2)[1:-1]), "bn-pages lays out an indented first "
           "line wrongly")
    expect(by_block(3)[0]["keep"] is False and by_block(4)[0]["keep"] is True, "the block after a heading is kept "
           "with it")
    expect(all(line["keep"] for line in by_block(5)[1:]) and by_block(5)[0]["gap"] == 40, "bn-pages lays out a block "
           "that is kept together wrongly")
    expect(by_block(6)[0]["gap"] == 16 + 20, "the space above a block is not the sum of its own and the previous "
           "block's")
    expect(by_block(7)[0]["starts"] and by_block(7)[0]["gap"] == 100, "bn-pages lays out a block that starts a page "
           "wrongly")
    expect([(line["begin"], line["end"], line["text"]) for line in by_block(8)] == [(0, 0, b"")], "bn-pages lays out "
           "a rule wrongly")
    # A picture of 2,000 by 1,000 is 220 high on a page 440 wide. The declared
    # height is 300, a picture without a size is 100 high, and the last one is
    # as high as the page.
    expect([by_block(number)[0]["height"] for number in (9, 10, 11, 12)] == [220, 300, 100, 760], "pictures' heights: "
           f"{[by_block(number)[0]['height'] for number in (9, 10, 11, 12)]}")
    expect(by_block(9)[0]["text"] == bytes([PICTURE]), "a picture that stands by itself is not one character")
    # The inline picture is as large, so it has a line to itself, between the
    # words before it and the words after it. The runs after it are in the
    # second, fourth, and third styles of the made-up face.
    around = by_block(13)
    expect([line["text"] for line in around[:2]] == [b"Words, then", bytes([PICTURE])] and around[1]["picture"] and
           around[1]["height"] == 220 and sorted(set(blocks[13]["styles"])) == [0, 1, 2, 3],
           f"bn-pages lays out an inline picture wrongly: {around[:3]}")
    expect([line["text"] for line in by_block(14)] == [b"one line", b"and another", b"", b"after an empty one"] and
           all(line["last"] for line in by_block(14)), "bn-pages does not end lines where the text has line ends")
    expect([(line["begin"], line["end"]) for line in by_block(15)] == [(0, 0)], "bn-pages lays out a block of nothing "
           "but spaces wrongly")
    expect([by_block(number)[0]["height"] for number in (16, 17, 18)] == [30, 24, 32], "lines' heights: "
           f"{[by_block(number)[0]['height'] for number in (16, 17, 18)]}")
    expect([(line["text"], line["height"]) for line in by_block(19)] == [(b"A caption first:", 20),
                                                                          (bytes([PICTURE]), 220)],
           "a block that is a picture has lines as high as the picture only where the picture comes first; one after "
           f"text stands on a line of its own: {by_block(19)}")
    # An em of the reader's 16 pixels is 64 quarters, so the margins are 192
    # together. The 1,568 that are left hold nine words (1,440), but not ten.
    expect(blocks[20]["rest"] == 1568 and all(len(line["text"].split()) == 9 for line in by_block(20)[:-1]),
           f"a margin in em uses the reader's text size, whatever the block's: lines are {blocks[20]['rest']} wide")
    # Three lines of nine words are beside the drop cap, and the first of them
    # begins with it. The lines below it hold ten words.
    capital = by_block(21)
    expect([len(line["text"].split()) for line in capital[:5]] == [9, 9, 9, 10, 10] and
           capital[0]["text"].startswith(b"Wabcd abcd") and capital[0]["width"] == 9 * 144 + 8 * 18,
           f"the lines beside a drop cap: {[line['text'][:12] for line in capital[:5]]}")
    expect([line["beside"] for line in capital[:5]] == [3, 2, 1, 0, 0] and
           [line["keep"] for line in capital[1:5]] == [True, True, False, False], "the lines beside a drop cap "
           "are kept with it")
    short = by_block(22)
    expect(len(short) == 1 and (short[0]["begin"], short[0]["height"], short[0]["beside"]) == (0, 40, 2) and
           short[0]["text"] == "\u201cAbcd abcd, said.".encode(), f"a block of one line beside a capital: {short}")
    expect(all(line["beside"] == 0 for line in by_block(23)) and len(by_block(23)[0]["text"].split()) == 10 and
           by_block(23)[0]["width"] == 58 + 10 * 144 + 9 * 18, "a capital that is too small to be dropped stays in "
           f"its line, in its own style: {by_block(23)[0]}")
    expect([line["beside"] for line in by_block(24)[:3]] == [2, 1, 0] and
           by_block(24)[0]["width"] == 10 * 144 + 9 * 18 and blocks[24]["capital"] == 1,
           f"a capital that a change of style ends: {by_block(24)[0]}")
    # Each small inline picture has a style that represents its width. The first
    # is 14 pixels wide, as the book shows it. The second is 10 by 28, and
    # becomes 7 wide at the line's height of 20. The ninth large picture, 2,000
    # by 1,000, becomes 40 by 20 in its line of text.
    small = next(number for number, block in enumerate(blocks) if block["characters"].startswith(b"Small pictures"))
    styles = [style for byte, style in zip(blocks[small]["characters"], blocks[small]["styles"]) if byte == PICTURE]
    expect(styles == [PICTURE_STYLE + 56, PICTURE_STYLE + 28] and len(by_block(small)) == 1 and
           not by_block(small)[0]["picture"], f"small inline pictures: {styles}, {by_block(small)}")
    nine = small + 1
    styles = [style for byte, style in zip(blocks[nine]["characters"], blocks[nine]["styles"]) if byte == PICTURE]
    expect(sum(1 for line in by_block(nine) if line["picture"]) == 8 and styles[8] == PICTURE_STYLE + 160 and
           by_block(nine)[-1]["text"].startswith(b"Nine " + bytes([PICTURE])), "the ninth large inline picture: "
           f"{styles}, {[line['text'] for line in by_block(nine)]}")
    # Each of the next three blocks is kept with the line before by its own
    # record. No record keeps the fourth. The fifth is kept by its own record
    # and by that of the fourth.
    expect([by_block(nine + after)[0]["keep"] for after in range(1, 6)] == [True, True, True, False, True],
           "bn-pages does not keep a block's first line with the line before it where the block's record says so")
    # A space is 18 wide, and the tab extends to 144. A line is 1,760 wide, so
    # an indentation is at most 880. The word that is 1,584 wide leaves room for
    # 176.
    listing = next(number for number, block in enumerate(blocks) if block["characters"].startswith(b"  if a:"))
    expect([(line["indent"], line["text"][:5]) for line in by_block(listing)] ==
           [(36, b"if a:"), (72, b"b = 1"), (144, b"c = 2"), (0, b""), (880, b"d"), (176, b"abcda"), (0, b"e")],
           f"a block that keeps its spaces: {[(line['indent'], line['text']) for line in by_block(listing)]}")
    # At 75% of the page's 1,760 quarters, a centered block is 1,320 wide with
    # 220 on each side, and its lines hold eight words. At 50%, each side would
    # be 440, but the limit of a fifth of the page reduces it to 352, so the
    # lines are 1,056 wide and hold six words.
    centered = [number for number, block in enumerate(blocks) if "width" in block["style"]]
    expect([(blocks[number]["left"], blocks[number]["rest"]) for number in centered] == [(220, 1320), (352, 1056)],
           f"centered blocks: {[(blocks[number]['left'], blocks[number]['rest']) for number in centered]}")
    expect([sorted({len(line["text"].split()) for line in by_block(number)[:-1]}) for number in centered] == [[8], [6]],
           f"the lines of centered blocks: {[[line['text'] for line in by_block(number)] for number in centered]}")
    # Pictures that are drop caps. Two lines of nine words are beside the first
    # two, and three beside the one that the book shows larger.
    first = centered[-1] + 1
    for number, beside in ((first, 2), (first + 1, 2), (first + 2, 3)):
        beside_it = by_block(number)
        expect([line["beside"] for line in beside_it[:beside + 1]] == list(range(beside, -1, -1)) and
               [len(line["text"].split()) for line in beside_it[:beside + 1]] == [9] * beside + [10] and
               beside_it[0]["text"].startswith(bytes([PICTURE]) + b"abcd abcd") and beside_it[0]["width"] == 9 * 144 + 8 * 18 and
               all(line["height"] == 20 for line in beside_it) and blocks[number]["capital"] == 1 and
               blocks[number]["narrower"] == 40 * beside * 2 + 16,
               f"the lines beside a drop cap that is a picture, in block {number}: "
               f"{[(line['beside'], line['width'], line['height'], line['text'][:12]) for line in beside_it[:4]]}")
    # A small picture that is not a drop cap stays in its line, and so does a
    # picture without a recorded size. A picture that is wider than a drop cap
    # may be, or as high as a drop cap of two lines, has a line to itself.
    for number, high in ((first + 3, 0), (first + 4, 220), (first + 5, 0), (first + 6, 40)):
        not_dropped = by_block(number)
        expect(all(line["beside"] == 0 for line in not_dropped), f"block {number} has a drop cap: {not_dropped[0]}")
        if high:
            expect(not_dropped[0]["text"] == bytes([PICTURE]) and not_dropped[0]["picture"] and
                   not_dropped[0]["height"] == high and not_dropped[1]["text"].startswith(b"abcd"),
                   f"a picture that is not a drop cap stands on a line of its own, in block {number}: {not_dropped[:2]}")
        else:
            expect(not_dropped[0]["text"].startswith(bytes([PICTURE]) + b"abcd") and not_dropped[0]["height"] == 20,
                   f"a picture that is not a drop cap stays in its line, in block {number}: {not_dropped[0]}")
    expect((by_block(first + 7)[0]["height"], by_block(first + 7)[0]["beside"]) == (220, 0),
           f"a picture too wide to be a drop cap, in a block that is a picture: {by_block(first + 7)[0]}")


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    tool, bundle_tool = sys.argv[1], sys.argv[2]
    work = Path(sys.argv[3])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        book = epub_tool.books(work)[0]
        bundle = work / "book.bundle"
        ran = run(bundle_tool, "make", book, bundle, "--written", 1_795_000_000)
        expect(ran.returncode == 0, f"bn-bundle make exited with {ran.returncode}")

        def write(number: int, chapter: dict) -> None:
            described = work / f"chapter-{number}.txt"
            described.write_bytes(to_text(chapter))
            wrote = run(bundle_tool, "write-chapter", bundle, number, described)
            expect(wrote.returncode == 0, f"bn-bundle write-chapter {number} exited with {wrote.returncode}: "
                   f"{wrote.stderr.decode()!r}")

        # Finds an entry of the table of contents that names an id, in a chapter
        # that this test does not use for anything else.
        data = bundle.read_bytes()
        offset, length = struct.unpack_from("<II", data, 48 + 36)
        contents = data[offset:offset + length]
        entries = []
        at = 0
        while at < len(contents):
            _, fragment, document, label = struct.unpack_from("<BBHH", contents, at)
            entries.append((document, contents[at + 6:at + 6 + fragment]))
            at += 6 + fragment + label
        entry, (document, fragment) = next((number, found) for number, found in enumerate(entries)
                                           if found[1] and found[0] not in (0, 1, 2, 3, 0xFFFF))

        # Chapter 3 has one block more than bn-pages keeps laid out at a time,
        # so a walk drops blocks while their lines are in use.
        chapters = {0: with_listings(with_tables(with_capitals(segment_tool.make_chapter(11, 40, [b"fr"], True), 1),
                                                 4), 6),
                    1: particular_chapter(),
                    3: with_listings(with_tables(with_capitals(segment_tool.make_chapter(12, 257, [], False), 2), 5),
                                     7)}
        # The entry's chapter has a block with the id that the entry names.
        led_to = with_capitals(segment_tool.make_chapter(13, 30, [], False), 3)
        ends = [index for index, thing in enumerate(led_to["things"]) if thing[0] == "end"]
        led_to["things"][ends[20] + 1:ends[20] + 1] = [("id", fragment)]
        chapters[document] = led_to
        for number, chapter in chapters.items():
            write(number, segment_tool.with_starts(chapter))

        checked = set_lines = 0
        figures = [[0, 0], [0, 0], [0, 0]]
        # The blocks whose records state a drop cap, those with a drop cap, and
        # those whose drop cap is a picture.
        capitals = [0, 0, 0]
        inlines = [0, 0]  # Inline pictures drawn in their lines, and how many of them are in cells.
        indented = [0, 0]  # Indented lines, and how many of them are in cells.
        rows = [0, 0]  # Rows laid out side by side, and how many of them have more than one line.
        long_words: list[int] = []  # Numbers of rows laid out in order because a word is too wide for its cell.
        for number, chapter in chapters.items():
            # The smaller page has no limits on the book's spacing.
            for smaller, geometry, (width, height), limits in (
                    (False, spacing(LIMITS), (1760, 760), LIMITS),
                    (True, ["--width", 1200, "--height", 400, *spacing(NO_LIMITS)], (1200, 400), NO_LIMITS)):
                if smaller and number != 0:
                    continue
                what = f"chapter {number}" + (" on a smaller page" if smaller else "")
                printed = lines_printed(tool, bundle, number, geometry)
                blocks = settled(tool, bundle, number, chapter, printed, width, height, what, limits, long_words)
                lines = check_lines(what, printed, blocks)
                units = units_of(lines, blocks)
                for unit in units:
                    expect(len(unit["records"]) == 1 and unit["records"][0]["cell"] == (0, 0) or
                           (unit["height"] <= height and len(unit["records"]) <= MOST_LINES),
                           f"{what}: bn-pages lays out the row from block {unit['block']} side by side, "
                           f"{unit['height']} high in {len(unit['records'])} lines on a page of {height}")
                rows[0] += sum(1 for unit in units if unit["records"][0]["cell"] != (0, 0))
                rows[1] += sum(1 for unit in units if len(unit["records"]) > 1)
                if number == 1:
                    check_particular(lines, blocks)
                set_lines += len(lines)
                indented[0] += sum(1 for line in lines if line["indent"])
                indented[1] += sum(1 for line in lines if line["indent"] and line["cell"] != (0, 0))
                checked += check_pages(tool, bundle, number, chapter, units, blocks, geometry, height, number,
                                       12 if number != 1 else 30)
                if not smaller:
                    for way, (pages, on_them) in enumerate(ways_through(units, height)):
                        figures[way][0] += pages
                        figures[way][1] += on_them
                    capitals[0] += sum(1 for block in blocks if block["says"])
                    capitals[1] += sum(1 for block in blocks if block["beside"])
                    capitals[2] += sum(1 for block in blocks if block["picture_beside"] and block["beside"])
                    for block in blocks:
                        drawn = sum(1 for style in block["styles"] if style >= PICTURE_STYLE)
                        inlines[0] += drawn
                        inlines[1] += drawn if "cell" in block else 0

        expect(inlines[0] >= 20 and inlines[1] >= 2, f"only {inlines[0]} inline pictures are drawn in their "
               f"lines in the chapters that this test writes, {inlines[1]} of them in cells")
        expect(indented[0] >= 50 and indented[1] >= 5, f"only {indented[0]} lines begin further in by their spaces in "
               f"the chapters that this test writes, {indented[1]} of them in cells")
        # The walk of the whole book must cover only the imported chapters.
        ran = run(tool, "walk", bundle, *spacing(LIMITS))
        expect(capitals[1] >= 6 and capitals[2] >= 6, f"only {capitals[1]} capitals are dropped in the chapters that "
               f"this test writes, {capitals[2]} of them pictures")
        expect(ran.returncode == 0 and ran.stdout.startswith(
            b"drop caps laid out %d, of %d blocks whose records state that they begin with one\nchapters 4, pages "
            % (capitals[1], capitals[0])),
               f"bn-pages walk of the book: {ran.returncode} {ran.stdout[:120]!r} {ran.stderr!r}; the chapters drop "
               f"{capitals[1]} capitals of {capitals[0]}")

        # The whole book in the three ways that the pages check uses.
        ran = run(tool, "figures", bundle, *spacing(LIMITS))
        said = ran.stdout.decode().split("\n")
        expect(ran.returncode == 0 and len(said) == 5 and said[0].startswith("chapters 4 of "),
               f"bn-pages figures: {ran.returncode} {ran.stdout!r} {ran.stderr!r}")
        for name, (pages, on_them), line in zip(("down", "up", "entered"), figures, said[1:4]):
            expect(re.fullmatch(f"{name}: pages {pages}, lines {on_them}, checksum [0-9a-f]{{8}}", line) is not None,
                   f"bn-pages figures prints {line!r}, and the script computes {pages} pages of {on_them} lines")
        checked += sum(pages for pages, _ in figures)

        check_full_pages(tool, bundle, chapters)

        expect(rows[0] >= 10 and rows[1] >= 4, f"only {rows[0]} rows are laid out side by side in the chapters that "
               f"this test writes, {rows[1]} of them of more than one line")
        expect(sum(long_words) >= 2, f"only {sum(long_words)} rows are laid out in order for a word too wide for its "
               "cell in the chapters that this test writes")

        # The entry of the table of contents must lead to the page that shows
        # its id.
        what = "the chapter an entry leads to"
        printed = lines_printed(tool, bundle, document, spacing(LIMITS))
        blocks = settled(tool, bundle, document, led_to, printed, 1760, 760, what)
        units = units_of(check_lines(what, printed, blocks), blocks)
        block = next(number for number, made in enumerate(blocks) if any(name == fragment for name, _ in made["ids"]))
        began = holding(units, unit_holding(units, block, 0), 760)
        got = page_printed(run(tool, "contents", bundle, entry, *spacing(LIMITS)), "contents")
        same_page(f"entry {entry} of the table of contents", got, units, began, down(units, began, 760), "down",
                  document)
        # An entry whose id is not in the chapter must lead to the chapter's
        # start.
        other = next((number for number, found in enumerate(entries)
                      if found[0] == document and found[1] and found[1] != fragment), None)
        if other is not None:
            got = page_printed(run(tool, "contents", bundle, other, *spacing(LIMITS)), "contents")
            same_page("an entry that names a place the chapter has not", got, units, 0, down(units, 0, 760), "down",
                      document)

        # The page above a chapter's first line is the last page of the nearest
        # earlier chapter that is imported, and chapter 2 is not.
        blocks = blocks_of(chapters[1], 1760, 760)
        before = units_of(check_lines("chapter 1", lines_printed(tool, bundle, 1, spacing(LIMITS)), blocks), blocks)
        began = up(before, len(before), 760)
        got = page_printed(run(tool, "back", bundle, 3, 0, 0, *spacing(LIMITS)), "back from a chapter's first line")
        same_page("the page above chapter 3's first line", got, before, began,
                  down(before, began, 760) if before[began]["starts"] else len(before),
                  "down" if before[began]["starts"] else "up", 1)
        expect(page_printed(run(tool, "back", bundle, 0, 0, 0), "back from the book's first line") is None,
               "bn-pages prints a page above the book's first line")

        # A saved place must lead to the same page after its chapter is written
        # again.
        place = ["page", bundle, 3, "source", blocks_of(chapters[3], 1760, 760)[100]["source"], 7]
        first = run(tool, *place).stdout
        write(3, chapters[3])
        expect(first and run(tool, *place).stdout == first, "bn-pages does not find a saved place again after its "
               "chapter is rewritten")

        # Requests that the tool must refuse, and files that it must report.
        ran = run(tool, "page", bundle, 2, "start")
        expect(ran.returncode == 1 and b"not imported" in ran.stderr, "a chapter that has not been imported: "
               f"{ran.stderr!r}")
        ran = run(tool, "page", bundle, 0, "id", "no-such-id")
        expect(ran.returncode == 1 and b"no such place" in ran.stderr, "an id that the chapter does not have: "
               f"{ran.stderr!r}")
        ran = run(tool, "page", bundle, 0, "somewhere")
        expect(ran.returncode == 2 and b"usage: " in ran.stderr, "a place in no form that bn-pages accepts: "
               f"{ran.returncode}")
        ran = run(tool, "walk", bundle, 0, "--height", 0)
        expect(ran.returncode == 2, f"a page height of zero: {ran.returncode}")
        ran = run(tool, "lines", book, 0)
        expect(ran.returncode == 1 and b"not a bundle" in ran.stderr, f"a file that is not a bundle: {ran.stderr!r}")
        spoiled = bytearray(bundle.read_bytes())
        record = record_of(bytes(spoiled), 0)
        spoiled[record["segment_offset"] + 2000] ^= 0x40
        (work / "spoiled.bundle").write_bytes(spoiled)
        ran = run(tool, "walk", work / "spoiled.bundle", 0)
        expect(ran.returncode == 1 and b"damaged" in ran.stderr, f"a chapter with a byte changed: {ran.returncode} "
               f"{ran.stderr!r}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-pages and Python agree on {set_lines} lines of {len(chapters)} chapters, and on {checked} pages "
          "chosen among them: the page down from a line, the page up to one, and the page that holds a place.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
