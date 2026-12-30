#!/usr/bin/env python3
"""End-to-end check of `bn-pages`, run by CTest.

`bn-pages` lays out a chapter of a bundle in pages: it reads the chapter
with the segment reader, lays out each block in lines with the firmware's
paragraph setter in the made-up face, and chooses pages among the lines
with the firmware's page chooser. lines_tool.py checks whether a
paragraph's lines are the best possible. This script checks the rest
against a second calculation that shares none of the code, for chapters
that the script makes up and `bn-bundle write-chapter` writes:

  - the lines of every block. Each line holds characters of the block as
    this script has it, in order, with nothing but spaces left out
    between two lines. A line is as wide as its characters add up to in
    the made-up face, each in its own style, and no wider than the
    block's margins and indent leave; where the words are all of one
    width, the lines are as full as that allows. A line is as high as
    the block's record says, with the space above it that the block and
    the one before ask for. It is kept with the line before, or starts a
    page, where the records say. A heading's second line and its last are
    kept with the line before whatever the records say, and so are the
    second line of a block that is kept with the one before, and what
    keeps a picture on a line of its own with its caption;
  - how far in the spaces that begin a line move its text, where the
    block's record says that its white space is as written: as wide as
    those spaces are, but no more than half the block's narrowest line,
    and less where the line's first word needs the room;
  - the marker before a block whose record marks it as the first block of
    a list item, which this script writes as CSS's counter styles do;
  - a drop cap that a block's record asks for, which this script works
    out from the block's characters and the made-up rules: which of the
    block's first characters it is, how many lines stand beside it, that
    those lines are narrower by it and kept together, that the first of
    them begins with it and is as wide as the rest of its characters, and
    that a block with fewer lines than its capital stands beside is as
    high as the capital;
  - a drop cap that is a picture, where a picture comes first in such a
    block: how many lines stand beside it by the size at which the book
    shows it, and how much narrower its own size makes them;
  - a picture among the words that stands on a line of its own, by the
    size at which the book shows it: that its line holds nothing else, is
    as high as the picture and is marked as such, and that the line before
    it and the line it is on end there;
  - a picture among the words that does not: that its line counts it as
    wide as the made-up setting draws it, as high as the book shows it but
    no higher than the line, and no wider than the block's lines or its
    cell;
  - every page of a chapter, going down from its first line, against the
    pages that this script chooses among those lines by adding up their
    heights over the whole chapter;
  - the page above a line, and the page shown when the chapter is entered
    at a place, with the place given as a block, as a count of
    characters, as a place in the source and as an id, against the same;
  - the same on a page of another size;
  - on a page so high that more lines fit on it than a page of the book
    viewer holds, that the page ends where the viewer's would, and that
    bn-pages reports it;
  - the number of pages and lines that `bn-pages figures` reports for each
    of its three ways through the book, as the pages check goes through
    one, against the pages that this script chooses in the same ways;
  - the page that an entry of the book's table of contents leads to; the
    last page of the chapter before, as the page above a chapter's first
    line; and a saved place, found again after its chapter is rewritten.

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

PICTURE = 0x1A  # The byte that stands for a picture among a block's characters.
# The first style that stands for a picture among the words: the style is this plus the picture's width.
PICTURE_STYLE = 0x8000
AS_WRITTEN = 8  # The bit of a block's breaking that states that its white space is kept as written.
TEXT_SIZE = 16
# The limits on a book's spacing that this test passes to bn-pages, which are the test's own and not the application's
# defaults: the most that a margin, an indent and a space may be, in thousandths of the page's width or height, and the
# least and the most that a line's height may be, in thousandths of its text's size; and the most that letter spacing may
# add after a character and take away, in thousandths of the text's size, which the made-up face has none of. None means
# no limit.
LIMITS = (200, 120, 300, 900, 2000, 250, 70)
NO_LIMITS = (None,) * 7
NARROW = b"iljtf.,;:'!|"
WIDE = b"mwMW"


# ---- A chapter's blocks, as this script has them ----

def whole(value: int, by: int) -> int:
    """Integer division that drops the remainder, rounding toward zero."""
    return abs(value) // by * (1 if value >= 0 else -1)


def held(value: int, least: int, most: int) -> int:
    return max(least, min(most, value))


def spacing(limits: tuple) -> list:
    """The option that tells bn-pages the limits."""
    return ["--spacing", ",".join("none" if value is None else str(value) for value in limits)]


def share(thousandths: int | None, of: int, none: int) -> int:
    """The given thousandths of a whole, with the remainder dropped; `none` where there is no limit."""
    return none if thousandths is None else of * thousandths // 1000


def centered(said: dict, left: int, right: int, width: int, page: int) -> tuple[int, int]:
    """The margins of a block, as `layout::CenteredMargins()` computes them. A block that the book centers, with a
    width and `auto` for both side margins (bit 0x40 of its breaking, and a width), receives the room that its margins
    and its width leave on the page, half on each side and the odd unit on the right. The caller then holds its margins
    within their limits, as it does any block's."""
    breaking = said["breaking"][0][0] if "breaking" in said else 0
    spare = page - left - right - width
    if "width" not in said or not breaking & 0x40 or spare <= 0:
        return left, right
    return left + spare // 2, right + spare - spare // 2


def quarters(length: tuple, width: int) -> int:
    """A length in quarters of a pixel: the sum of its three amounts, each rounded toward zero. The first amount is a
    number of 64ths of the reader's text size, whatever the size of the block's own text."""
    return whole(length[0] * TEXT_SIZE * 4, 64) + whole(length[1], 2) + whole(length[2] * width, 6400)


def pixels(length: tuple, width: int) -> int:
    return whole(quarters(length, width), 4)


def book_picture(declared_width: tuple, declared_height: tuple, size: tuple | None) -> tuple[int, int]:
    """How wide and how high a book shows a picture, in CSS pixels: as its document declares it, with the side that
    the document does not declare in proportion to the picture's own size, and within both where it declares both.
    An em is 16 pixels and a percentage declares nothing. Both are 0 where the chapter records no size."""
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
    """Whether a picture among the words stands on a line of its own: where it is at least as high as a drop cap of
    two lines, or wider than one may be. A picture of no size stays among the words."""
    wide, high = shown
    return wide != 0 and (wide > 160 or min(high * 1000 // 16, 65535) >= 1800)


def picture_line(declared: tuple, size: tuple | None, width: int, height: int) -> int:
    """The height of a picture scaled to fit the page, or its declared height or 100 if its size is unknown."""
    line = pixels(declared, width)
    line = line if line > 0 else 100
    if size is not None:
        wide, high = size
        across = width // 4
        line = whole(high * across, wide) if wide > across else high
    return held(min(line, height), 1, 65535)


def inline_width(size: tuple, shown: int, line: int, room: int) -> int:
    """How wide a picture among the words is in its line, in quarters of a pixel, where the book shows it `shown`
    pixels high: as high as that, but no higher than its line, and as wide as that makes it, keeping its shape, but no
    wider than `room` pixels, or than a style can state."""
    across, down = size
    high = held(shown, 1, held(line, 1, 65535))
    wide = max((across * high + down // 2) // down, 1)
    return min(wide, held(room, 1, 0x7FFF // 4)) * 4


def picture_lines(shown: tuple[int, int]) -> int:
    """How many lines a picture that is a drop cap stands beside: as many as a letter as large as the picture is
    high, in a text of 16 pixels, and none for a picture wider than 160 pixels or of no size."""
    wide, high = shown
    if wide == 0 or wide > 160:
        return 0
    size = min(high * 1000 // 16, 65535)
    return 0 if size < 1800 else 2 if size <= 4000 else 3


def character_width(first: int, style: int) -> int:
    """The width, in the made-up face, of the character that begins with this byte. In a style that stands for a
    picture, every byte that does not continue a character is a picture as wide as the style states."""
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
    """Where a block is in a table, if it is in a cell: how deeply its table is nested, which table, its row and
    column, and how many columns it spans."""
    if "table" not in block["style"]:
        return None
    table, row, column, _, span, _, depth = block["style"]["table"][0]
    return None if depth == 0 else (depth, table, row, column, max(span, 1))


def starts_of(block: dict) -> tuple | None:
    """Where a block in a cell says its row and its table begin, each as a number of blocks back."""
    if table_place(block) is None or "starts" not in block["style"]:
        return None
    return block["style"]["starts"][0]


def rows_of(blocks: list[dict]) -> list[dict]:
    """The rows of tables. A row is a run of consecutive blocks that say their row begins at the same block. For each
    row, the function also returns its table's first block, and whether any block of the row is in a table inside a
    cell."""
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
    """How many columns a table's first row reaches, counting spans, over the row's blocks in cells of the outermost
    table. The first row is the run of blocks, from the table's first, that say both their row and their table begin
    there."""
    columns = 0
    for number in range(first, len(blocks)):
        if (starts_of(blocks[number]) or ())[:2] != (number - first, number - first):
            break
        depth, _, _, column, span = table_place(blocks[number])
        if depth == 1:
            columns = max(columns, column + span)
    return columns


def column_edges(columns: int, said: list | None, width: int, gap: int) -> tuple[list, list, int] | None:
    """Where each of a row's columns begins, and where the last ends plus a gap, on a page whose text has the given
    width. The widths come from what the writer measured of the table's columns (`said`: each column's longest word
    and longest block, in characters). Each character counts as wide as the made-up face's average over
    `etaoinshrdlu`, and a word's characters half as wide again. Each column is at least as wide as its longest word
    and a tenth of the page, and at most as wide as its longest block. Where all the columns fit at their most, the
    room left over goes to them in proportion to their most; otherwise it goes in proportion to how much each one's
    most exceeds its least. Where the least widths do not fit, a column needs its longest word's width, of which nine
    characters count, each nine eighths as wide as a character, and at least a twentieth of the page. Where those do
    not fit either, the gap is halved. The room left over then goes in proportion to how much each one's least exceeds
    its need; or, where the needs still do not fit, the columns that need the most are as wide as each other, and the
    others have what they need. The columns are even where the table has no columns page or has more
    than sixteen columns. Also returns each column's least width, which is the narrowest a column may be where nothing
    says what its cells need, and the gap. Returns None where even columns would be too narrow."""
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
        # From the column that needs the least, each has what it needs while the rest could have as much.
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
    """What a block's margins come to inside its cell. Where there is another column on a side (`beside`), the margin
    on that side is at most two gaps. The two share, in proportion, what the cell's columns have beyond their least
    widths (`spare`) where they would take more."""
    left, right = (min(margin, 2 * gap) if other else margin for margin, other in zip((left, right), beside))
    spare = max(spare, 0)
    if left + right <= spare:
        return left, right
    left = left * spare // (left + right)
    return left, spare - left


def stretches(block: dict) -> list[int]:
    """The widths of the stretches of a block's characters in which no line may end without cutting a word: its words,
    but that a line may end on either side of a picture or of a Chinese character. The words that this test writes have
    no hyphen or address in them."""
    widths = [0]
    for byte, style in zip(block["characters"], block["styles"]):
        if byte in b" \t\r\n" or byte == PICTURE or 0xE3 <= byte <= 0xE9:
            widths.append(0)
        else:
            widths[-1] += character_width(byte, style)
    return widths


def cuts_a_word(characters: bytes, end: int) -> bool:
    """Whether a line that ends at `end` cuts one of those words."""
    if end == len(characters) or characters[end] in b" \t\r\n":
        return False
    before = characters[:end].decode(errors="replace")[-1:]
    after = characters[end:end + 4].decode(errors="replace")[:1]
    return not any(one == chr(PICTURE) or 0x3000 <= ord(one) < 0xA000 for one in (before, after))


def blocks_of(chapter: dict, width: int, height: int, in_order: frozenset = frozenset(),
              limits: tuple = LIMITS) -> list[dict]:
    """Each block of a chapter: its characters, the style of each byte, and what its record amounts to on a page
    whose text has the given width and height. A row of a table that the made-up rules would lay out side by side is
    laid out that way, except for the rows whose first blocks are in `in_order` and the rows that hold a picture wider
    than its cell. Each block of such a row is in its
    cell's columns, which are as many as its table's first row has and share the page's text less 32 between each
    two, as column_edges() works them out. The block's own margins are inside its cell, as in_cell() works out, and
    the block has no drop cap."""
    blocks: list[dict] = []
    block = None
    style = 0
    before = 0
    waiting: list[tuple] = []  # The ids found between two blocks, which belong at the start of the next.
    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            # A capital that the block begins with ends at or before `cap_end`: the first picture, or the first
            # style item that has characters before it. `cap_run` is the last style item with no characters before
            # it: its style in the made-up face, and its size.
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
            # The picture's number, its declared height, where it stands, and its declared width.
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
        # Each margin is held between zero and its limit. The indent is held to its own limit and added to the margin
        # on the side where lines start, reaching back at most to the page's edge. No line may be narrower than a
        # tenth of the page; within that, the left margin and the first line's margin on its starting side are kept
        # as far as possible.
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
        # On the page, whatever a cell makes of them later.
        made["page_rest"], made["page_first"] = made["rest"], made["first"]
        # Lines are one and a quarter times the text's size apart where the block specifies no line height, or zero,
        # which is `line-height: normal`. Otherwise they are as far apart as the block specifies, held to their
        # limits in terms of the text's size, with the least winning where the two limits cross.
        of_size = lambda thousandths: whole(TEXT_SIZE * size * thousandths, 1_000_000)  # noqa: E731
        line = of_size(1250)
        if "line" in said and any(said["line"][0]):
            multiple, *amounts = said["line"][0]
            line = of_size(multiple) if multiple else pixels(tuple(amounts), width)
            line = max(line if most_line is None else min(line, of_size(most_line)), of_size(least_line or 0))
        # A picture that comes before any character of a block whose record states a drop cap is the capital. It
        # stands beside as many lines as the size at which the book shows it calls for, is as high as those lines,
        # and is as wide as that makes it, in quarters of a pixel. It is not dropped where its size calls for no line,
        # or where it would leave a line narrower than a tenth of the page.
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
        # A block that is a picture, where the picture comes before any text and is not dropped.
        made["text_line"] = held(line, 1, 65535)
        if made["kind"] == 4 and made["pictures"] and made["pictures"][0][2] == 0:
            picture, declared, _, _ = made["pictures"][0]
            line = picture_line(declared, chapter["sizes"].get(picture), width, height)
        made["picture_line"] = held(line, 1, 65535)
        made["line"] = made["text_line"] if made["picture_beside"] else made["picture_line"]
        most_space = min(share(most_space, height, 65535), 65535)
        space = held(pixels(said["before"][0], width), 0, most_space) if "before" in said else 0
        breaking = said["breaking"][0][0] if "breaking" in said else 0
        # A block that continues the one before belongs to its paragraph: there is no space between them, and its
        # first line is kept with the line before as the paragraph's lines are kept with each other.
        made["carries"] = bool(breaking & 0x80)
        made["together"] = bool(breaking & 4)
        made["gap"] = 0 if made["carries"] else held(space + after_before, 0, 65535)
        made["kept"] = made["together"] if made["carries"] else kept or bool(breaking & 0x800)
        made["starts"] = number == 0 or bool(breaking & 1)
        made["heading"] = made["kind"] == 2 or bool(breaking & 2)
        after_before = held(pixels(said["after"][0], width), 0, most_space) if "after" in said else 0
        kept = bool(breaking & 2)
        # The capital is as many of the block's first characters as its record states. A character is a lead byte and
        # as many continuation bytes after it as the lead byte announces. Depending on its size, the capital stands
        # beside two lines or three, or is not dropped; and it is not dropped where it would leave a line narrower
        # than a tenth of the page.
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
        # The first line loses its indent, so the lines beside the capital are measured from the width of the lines
        # after them.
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
    # What the writer measures of each table's columns for its columns page.
    said = {table["first"]: table["columns"] for table in facts_of(chapter)["tables"]}
    # How wide each block's lines are before any is set in a cell: a row's columns share its first block's width.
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
            # The sides of the cell where there is another column: before it and after it, in the row's direction.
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
    # The pictures among the words that stand on lines of their own, eight at most in a block, by where each is, with
    # the height of its line: none in a block with a drop cap beside its lines, and not the first picture of a block
    # that is a picture, whose lines are as high as it.
    for made in blocks:
        made["lone"] = {}
        for picture, declared, at, declared_width in made["pictures"] if not made["beside"] else []:
            if len(made["lone"]) == 8:
                break
            own = chapter["sizes"].get(picture)
            if not (at == 0 and made["kind"] == 4) and stands_alone(book_picture(declared_width, declared, own)):
                made["lone"][at] = picture_line(declared, own, width, height)
    # The other pictures among the words, but for a dropped capital and the first picture of a block that is a
    # picture, are drawn in their lines, each in a style that stands for its width: as high as the book shows it, no
    # higher than the block's lines, and no wider than the narrower of its first line and its other lines, or than its
    # cell's room less the first line's indent. A picture whose size is not known stays in the style of its text.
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
    # At its page height a picture can round to exactly the width of its cell.
    # Compare whole pixels after rounding, even for a picture only one pixel high.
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


# ---- What bn-pages prints ----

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
    """A line as bn-pages prints one."""
    fields, _, text = printed.partition(b" |")
    words = fields.split(b" ")
    # A line of a table row laid out side by side also states where its cell's columns begin and how wide they are,
    # and a line that begins with spaces in a block that keeps them, how far in they move its text.
    named = dict(zip(words[7::2], words[8::2]))
    expect(len(words) % 2 == 1 and set(named) <= {b"cell", b"indent"}, f"a line printed as {printed!r}")
    left, _, room = named.get(b"cell", b"0+0").partition(b"+")
    cell = (int(left), int(room))
    block, begin, end, width, height, gap, flags = words[:7]
    # A digit among the flags is the number of lines beside a drop cap from this line down.
    return {"block": int(block), "begin": int(begin), "end": int(end), "width": int(width), "height": int(height),
            "gap": int(gap), "keep": b"k" in flags, "starts": b"s" in flags, "hyphen": b"h" in flags,
            "last": b"l" in flags, "beside": int(bytes(flag for flag in flags if 0x30 <= flag <= 0x39) or b"0"),
            "row": b"r" in flags, "picture": b"p" in flags, "cell": cell, "indent": int(named.get(b"indent", b"0")),
            "text": unescaped(text)}


def lines_printed(tool: str, bundle: Path, chapter: int, geometry: list) -> list[tuple[dict, list[dict]]]:
    """Every block of a chapter with its lines, as bn-pages lines prints them."""
    ran = run(tool, "lines", bundle, chapter, *geometry)
    expect(ran.returncode == 0, f"bn-pages lines {chapter} exited with {ran.returncode}: {ran.stderr.decode()!r}")
    blocks: list[tuple[dict, list[dict]]] = []
    for printed in ran.stdout.split(b"\n")[:-1]:
        if printed.startswith(b"block "):
            words = printed.split(b" ")
            # Then the block's marker, and the marker of each outer item, each named.
            named = [(words[at], words[at + 1].decode()) for at in range(12, len(words) - 1, 2)]
            blocks.append(({"block": int(words[1]), "kind": int(words[3]), "level": int(words[5]),
                            "characters": int(words[7]), "before": int(words[9]), "lines": int(words[11]),
                            "marker": "".join(text for name, text in named if name == b"marker"),
                            "outer": [text for name, text in named if name == b"outer"]}, []))
        else:
            blocks[-1][1].append(line_of(printed))
    return blocks


def page_printed(ran: subprocess.CompletedProcess, what: str) -> dict | None:
    """A page as bn-pages prints one; None for "no page"."""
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
    """The marker before a block whose record has one."""
    if "marker" not in style:
        return ""
    return text_of_marker(*style["marker"][0][:2])


def outer_texts(style: dict) -> list[str]:
    """The markers of the outer items of a block whose record has them, each that has text."""
    values = style["marker"][0][2:] if "marker" in style else ()
    texts = [text_of_marker(values[at], values[at + 1]) for at in range(0, len(values), 5)]
    return [text for text in texts if text]


def text_of_marker(kind: int, number: int) -> str:
    """A marker, as CSS's predefined counter styles write it: the bullets; decimal digits, at least two of them for
    a leading zero; letters from 1, with z followed by aa; roman numerals from 1 to 3999; decimal digits where a
    style cannot write the number; and a period after a number."""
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
    """How wide the spaces are that a block's text has before the line that begins at `begin`, where the previous line
    ends at `at`, or the block's first line may begin there. A tab reaches to the next multiple of eight spaces. 0
    for a line that the text wraps onto, which follows no line end in the text."""
    before, line_end, spaces = block["characters"][at:begin].rpartition(b"\n")
    if not first and not line_end:
        return 0
    width = 0
    for offset in range(begin - len(spaces), begin):
        space = 18 + 4 * block["styles"][offset]
        width = (width // (8 * space) + 1) * 8 * space if block["characters"][offset] == 9 else width + space
    return width


def check_indent(here: str, line: dict, block: dict, at: int, begin: int, first: bool) -> None:
    """Checks how far in a line's text begins. The line's own text begins at `begin`, after a drop cap if it has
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
    # Where the first word does not fit after all of the spaces, how much of it stays on the line depends on where a
    # line may end inside it.
    expect(line["indent"] == most if most + word <= narrowest else line["indent"] <= most, f"{here}: the line is "
           f"{line['indent']} in, its spaces are {most} wide, and its first word is {word}, on lines of {narrowest}")


def check_lines(what: str, printed: list, blocks: list[dict], width_of=None) -> list[dict]:
    """Checks what bn-pages prints of each block's lines against the block. Returns every line of the chapter, in
    order. `width_of`, given a block and one of its lines, returns how wide the line should be, or None for a line
    whose width is not checked; without it, the function adds up a line's characters in the made-up face."""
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
        # A block laid out by rules other than the made-up ones has no entries for a capital, and no drop cap.
        beside, capital, narrower = block.get("beside", 0), block.get("capital", 0), block.get("narrower", 0)
        # A picture that stands on a line of its own has a line that holds nothing else and is as high as it.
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
            # The first line beside a drop cap begins with the capital, which is not laid out in the line: the
            # line's width counts what comes after the capital, less the spaces left out at a block's start.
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
            # The line is as wide as its characters add up to, each in its
            # own style; a tab counts as a space.
            width = 0
            for offset in range(set_from, line["end"]):
                style = block["styles"][offset]
                width += 18 + 4 * style if characters[offset] in b" \t\r" else character_width(characters[offset], style)
            if width_of is not None:
                width = width_of(block, line)
                width = line["width"] if width is None else width
            expect(line["width"] == width and not line["hyphen"], f"{here}: the line is {line['width']} wide, and its "
                   f"characters add up to {width}")
            # A line beside a drop cap may be as wide as the lines after it, less the capital: the first line
            # loses its indent.
            most = block["first"] if index == 0 and "indent" in block["style"] else block["rest"]
            most = block["rest"] - narrower if index < beside else most
            several = len(characters[set_from:line["end"]].decode(errors="replace")) > 1
            expect(width + line["indent"] <= most or not several, f"{here}: the line is {width} wide and "
                   f"{line['indent']} in, in a block whose lines may be at most {most}")
            # The last line of a block that has fewer lines than its capital stands beside is also as high as the
            # lines that the block lacks.
            high = block["line"] * (beside - index if index == len(lines) - 1 and index < beside else 1)
            high = lone[line["begin"]] if alone[index] else high
            expect(line["height"] == min(high, 65535), f"{here}: the line is {line['height']} high, and the block's "
                   f"lines are {block['line']} high")
            expect(line["picture"] == alone[index], f"{here}: bn-pages marks wrongly whether the line is a picture "
                   "that stands on a line of its own")
            expect(line["gap"] == (block["gap"] if index == 0 else 0), f"{here}: the space above the line is "
                   f"{line['gap']}")
            # A line in a row laid out side by side is in its cell, and the page chooser counts it as one line
            # with the row's first line, which alone carries what is kept and what starts a page.
            expect(line["cell"] == block.get("cell", (0, 0)), f"{here}: bn-pages places the line in a cell at "
                   f"{line['cell']}, and the script's rows place it at {block.get('cell')}")
            in_row = "cell" in block and not (index == 0 and block["row"]["first"] == number)
            expect(line["row"] == in_row, f"{here}: bn-pages marks wrongly whether the line counts as one with the "
                   "row's first")
            # A row with a word that its cell would show in two pieces is laid out in order instead.
            expect("cell" not in block or block["rest"] >= block["page_rest"] or
                   not cuts_a_word(characters, line["end"]), f"{here}: the line cuts a word in a cell of a row laid "
                   "out side by side")
            # A heading's second line and its last line are kept with the line before, and so are the second line of
            # a block that is kept with the one before, a picture under a caption of one line, and the last line of a block with a
            # picture on a line of its own. Where a block continues the one before or continues in the next, this
            # applies to the paragraph: its second line may be in the block before, and its last line in the block
            # after.
            # A picture that begins a block of a table's row after the row's first, as a block that is a picture
            # or on a line of its own, is kept with the end of the cell before it.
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
            # The last line of its paragraph (a block that continues in the next does not end its paragraph), a
            # line that ends at a line end in the text, and a line that a picture on a line of its own ends, or that
            # such a picture is on.
            asked = b"\n" in characters[line["end"]:len(characters) if final else lines[index + 1]["begin"]]
            forced = not final and (alone[index] or alone[index + 1])
            expect(line["last"] == ((final and not carried_on) or asked or forced), f"{here}: bn-pages marks wrongly "
                   "whether the line is the last of its paragraph")
        expect(not characters[at:].strip(b" \t\r\n"), f"{where}: bn-pages skips text after the block's last line")
        every += lines
    return every


# ---- Rows of tables, as the page chooser sees them ----

TALLEST = 65535  # The highest page that bn-pages lays out.
MOST_LINES = 128  # The most lines that a page of the book viewer holds, and so a page of bn-pages (PageFinder::kMostLines).


def row_height(records: list[dict], blocks: list[dict], high=lambda line: line["height"]) -> int:
    """How high a row laid out side by side stands: the height of its highest cell, whose blocks stand one below
    another, with the space between two of them above the second and no space above the cell's first. `high` returns
    how high a line is."""
    row = blocks[records[0]["block"]]["row"]
    columns = max(table_of(blocks, row["table"]), 1)  # A cell beyond the last column is placed in the last.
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
    """The chapter's lines as the page chooser sees them: a row laid out side by side counts as one line, as high as
    its highest cell, with the space above its first line and whether its first line is kept. Each has the records
    that a page holds for it."""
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
    """The chapter's blocks, with the rows that the made-up rules would lay out side by side but bn-pages laid out in
    order. Each such row must hold a word too wide for a line of its cell, be higher than the page, or have more lines
    than the `most` that a page holds. The function checks the last two from the row's lines on the highest page there
    may be, with the most lines there may be, where the row is laid out side by side and its lines hold the same
    characters, taking each line as high as its block's lines are on this page, and a picture that stands on a line of
    its own as high as its line is on this page. `counts` receives how many of the rows hold such a word."""
    blocks = blocks_of(chapter, width, height, limits=limits)
    rows = {block["row"]["first"]: block["row"] for block in blocks if "row" in block and block["row"]["side"]}
    in_order = frozenset(first for first in rows if printed[first][1][0]["cell"] == (0, 0))
    if not in_order:
        return blocks
    # The rows with a word wider than the narrowest line of its cell, where the block's lines are wider on the page.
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
        # Laid out in order on the highest page as well: each block of the row has at least as many lines as the
        # widths of its characters, spaces aside, fill in its cell, or in its widest word where that is wider, and a
        # line for each picture that stands on a line of its own.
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
    """How high the lines from `first` up to `end` stand on a page that begins with `first`."""
    height = lines[first]["height"] + (lines[first]["gap"] if lines[first]["starts"] else 0)
    return height + sum(line["gap"] + line["height"] for line in lines[first + 1:end])


def may_begin(line: dict) -> bool:
    return line["starts"] or not line["keep"]


def refused(lines: list[dict], first: int, page: int, most: int | None = None) -> int:
    """The first line that a page that begins with `first` has no room for, if it holds `most` lines at the most, with
    each line of each cell of a table's rows counted."""
    end = first + 1
    while end < len(lines) and not lines[end]["starts"] and height_of(lines, first, end + 1) <= page and (
            most is None or len(records_of(lines, first, end + 1)) <= most):
        end += 1
    return end


def down(lines: list[dict], first: int, page: int, most: int | None = None) -> int:
    """Where a page that begins with `first` ends, if it holds `most` lines at the most: before the line that it has no
    room for, or before the lines above that one which are kept with it."""
    end = refused(lines, first, page, most)
    if end < len(lines) and not lines[end]["starts"] and lines[end]["keep"]:
        for place in range(end - 1, first, -1):
            if not lines[place]["keep"]:
                return place
    return end


def up(lines: list[dict], end: int, page: int) -> int:
    """Where a page that ends before `end` begins."""
    highest = end - 1
    while highest > 0 and not lines[highest]["starts"] and height_of(lines, highest - 1, end) <= page:
        highest -= 1
    for place in range(highest, end):
        if may_begin(lines[place]):
            return place
    return highest


def holding(lines: list[dict], asked: int, page: int) -> int:
    """Where the page that is to show the line `asked` begins."""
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
    """How many of the lines, as the page chooser sees them, begin before a place. A row that holds the place
    begins before it, unless the place is where the row begins."""
    return sum(1 for unit in units if (unit["block"], unit["begin"]) < (block, into))


def unit_holding(units: list[dict], block: int, into: int) -> int:
    """The line, as the page chooser sees it, that holds a place: a row that holds the place's block; otherwise the
    block's last line that begins at or before the place; otherwise the block's first line."""
    for index, unit in enumerate(units):
        if unit["block"] < block <= unit["last_block"]:
            return index
    found = [index for index, unit in enumerate(units) if unit["block"] == block]
    return max([index for index in found if units[index]["begin"] <= into] or found[:1])


def check_pages(tool: str, bundle: Path, number: int, chapter: dict, units: list[dict], blocks: list[dict],
                geometry: list, page: int, seed: int, many: int) -> int:
    """Checks every page going down, and `many` pages reached in each of the other ways, from lines both in rows of
    tables and outside them. Returns how many pages it checked against this script's."""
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

    # The page that begins with a line, the page above it, and the page
    # shown when the chapter is entered at a place, from where a line
    # begins: the line, or the row it belongs to.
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
        # Entered partway into the line: as a block and characters, and as
        # a count of the chapter's characters.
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
    # A place at or past the chapter's last character is its end: the same page.
    total = blocks[-1]["before"] + blocks[-1]["count"]
    got = page_printed(run(tool, "page", bundle, number, "characters", total, *geometry), f"{what}: page at the end")
    same_page(f"{what}: entered at its end", got, units, began,
              down(units, began, page) if units[began]["starts"] else len(units),
              "down" if units[began]["starts"] else "up", number)
    got = page_printed(run(tool, "page", bundle, number, "start", *geometry), f"{what}: page start")
    same_page(f"{what}: entered at its start", got, units, 0, down(units, 0, page), "down", number)

    # A saved place: the last block that begins at or before a place in
    # the source, and a number of characters into it. Then an id.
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
    """Checks the pages of a page so high that more lines fit on it than a page of the book viewer holds. bn-pages ends
    such a page where the viewer would, and reports it, except in `figures`, which has room for every line."""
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
            # A page is cut short if it would have taken another line with more records. It may still end where it
            # would have ended with them, since lines that are kept together go to the next page together.
            cut_short = refused(units, first, height, MOST_LINES) < refused(units, first, height)
            ran = run(tool, "forward", bundle, number, units[first]["block"], units[first]["begin"], *geometry)
            said = ran.stdout.split(b"\n")[0].endswith(b" cut-short")
            expect(said == cut_short, f"{what}: the page from {named(units, first)} has {count} lines, and bn-pages says "
                   f"that it was {'' if said else 'not '}cut short")
            full += cut_short
            first = end
        expect(first == len(units), f"{what}: bn-pages walk prints {len(pages)} pages, which end at {named(units, first)}")
        # The rows that have more lines than a page of the viewer holds are laid out side by side in `figures`.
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
    """The number of pages and lines in a chapter for each of the ways `bn-pages figures` goes through it: down from
    its first line, each page starting where the one before ended; up from its end, each page being the one above
    the page before; and, for each page found going down, the page shown when the chapter is entered at that page's
    first line."""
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
    """The chapter with some runs of its blocks turned into the cells of tables: rows of up to four columns, with an
    occasional cell that spans two columns, an occasional cell of two blocks, and an occasional block in a table
    inside a cell."""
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
    """The chapter with some capitals large enough to be dropped: where a block's record says it begins with a drop
    cap and a style item comes before its text, the function usually gives the style item a size at which the made-up
    rules drop a capital."""
    rng = random.Random(seed)
    things = chapter["things"]
    for index in range(len(things) - 1):
        thing, after = things[index], things[index + 1]
        if (thing[0] == "block" and "breaking" in thing[4] and (thing[4]["breaking"][0][0] >> 8) & 3 and
                after[0] == "style" and rng.random() < 0.8):
            things[index + 1] = after[:6] + (rng.choice([1800, 2500, 4000, 4001, 6000]), after[7])
    # Some of those blocks begin with a picture instead, of every size and declared in every way: its own size or
    # none, a declared height or width that makes it a small picture in its line, a capital beside two lines or
    # three, or wider than a capital is.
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
    """The chapter with half of its blocks kept as written: some of the spaces in their text become line ends, with
    spaces and tabs after them."""
    rng = random.Random(seed)
    things = chapter["things"]
    kept = False
    room = 0
    for index, thing in enumerate(things):
        if thing[0] == "block":
            kept = rng.random() < 0.5
            room = 400  # How many characters this block may still gain, well within what a block may have.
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


# ---- A chapter written for particular cases ----

def plain(kind: int, source: int, text: bytes, style: dict | None = None) -> list[tuple]:
    return [("block", kind, 2 if kind == 2 else 0, source, style or {}), ("text", text), ("end",)]


def particular_chapter() -> dict:
    """Blocks whose lines and pages are known before bn-pages lays them out."""
    things: list[tuple] = []
    # Words all of one width: a lowercase letter is 36 and a space 18, so a
    # word of four letters and the space before it are 162, and a line
    # holds as many as its width has room for.
    even = b" ".join([b"abcd"] * 400)
    things += plain(1, 10, even)
    things += plain(1, 20, even, {"left": ((0, 320, 0), True), "right": ((64, 0, 640), False)})
    things += plain(1, 30, even, {"indent": ((200, 0, 0), True)})
    # A heading that is kept with what follows it, at the foot of a page; a
    # block that is kept together; a page break where the book requests one.
    things += plain(2, 40, b"A heading that is kept with the next", {"breaking": ((2,), True)})
    things += plain(1, 50, even)
    things += plain(1, 60, b" ".join([b"kept"] * 300), {"breaking": ((4,), False), "before": ((0, 320, 0), True),
                                                        "after": ((0, 160, 0), True)})
    things += plain(1, 70, b"After a space that both blocks asked for.", {"before": ((64, 0, 0), False)})
    things += plain(1, 80, b"A new page begins here.", {"breaking": ((1,), True), "before": ((0, 800, 0), True)})
    # A rule; a picture that stands by itself, whose size is known and is
    # wider than the page; one whose size is only declared; one about which
    # nothing is known; and a picture among words.
    things += [("block", 5, 0, 90, {}), ("end",)]
    things += [("block", 4, 0, 100, {}), ("picture", 7, 0, (0, 0, 0), (0, 0, 0), b"a wide picture"), ("end",)]
    things += [("block", 4, 0, 110, {}), ("picture", 8, 0, (0, 0, 0), (0, 2400, 0), b"declared"), ("end",)]
    things += [("block", 4, 0, 120, {}), ("picture", 65535, 0, (0, 0, 0), (0, 0, 0), b""), ("end",)]
    things += [("block", 4, 0, 125, {}), ("picture", 9, 0, (0, 0, 0), (0, 0, 0), b"too tall"), ("end",)]
    things += [("block", 1, 0, 130, {}), ("text", b"Words, then "), ("picture", 7, 1, (0, 0, 0), (0, 0, 0), b""),
               ("text", b" and words again, "), ("style", 1, 0, 0, False, 0, 1000, 0), ("text", b"bold, "),
               ("style", 3, 0, 0, False, 0, 1000, 0), ("text", b"bold and italic, "),
               ("style", 2, 0, 0, False, 0, 1000, 0), ("text", b"italic."), ("end",)]
    # Text with line ends in it, and a block of nothing but spaces.
    things += plain(1, 140, b"one line\nand another\n\nafter an empty one")
    things += plain(1, 150, b"   ")
    # Text larger and smaller, with lines spaced further apart.
    things += plain(1, 160, even[:900], {"size": ((1500,), True)})
    things += plain(1, 170, even[:900], {"size": ((750,), False), "line": ((2000, 0, 0, 0), True)})
    things += plain(1, 180, even[:900], {"line": ((0, 0, 256, 0), True)})
    # A block that is a picture, whose picture comes after text: its lines
    # are as high as text.
    things += [("block", 4, 0, 185, {}), ("text", b"A caption first: "),
               ("picture", 7, 0, (0, 0, 0), (0, 0, 0), b"then the picture"), ("end",)]
    # Text half as large again, with margins of one em and two em as the
    # format stores them: in the reader's text size, not the block's.
    things += plain(1, 187, even[:900], {"size": ((1500,), True), "left": ((64, 0, 0), True),
                                         "right": ((128, 0, 0), False)})
    # A drop cap. A W is 54: at five times the block's size, it stands
    # beside three lines, which are 3 * 54 + 16 = 178 narrower and hold nine
    # words where the others hold ten.
    dropped = {"breaking": ((256,), True)}
    things += [("block", 1, 0, 188, dropped), ("style", 0, 0, 0, False, 0, 5000, 0), ("text", b"W"),
               ("style", 0, 0, 0, False, 0, 1000, 0), ("text", even[:1600]), ("end",)]
    # A quotation mark and a letter, twice the size, in a block of one
    # line: the line is as high as the two the capital stands beside.
    things += [("block", 1, 0, 189, {"breaking": ((512,), True)}), ("style", 2, 0, 0, False, 0, 2000, 0),
               ("text", "\u201cA".encode()), ("style", 0, 0, 0, False, 0, 1000, 0), ("text", b"bcd abcd, said."), ("end",)]
    # A capital that is too small to be dropped and stays in its line, bold
    # as its style item makes it: the record states two characters, and the
    # style changes after one.
    things += [("block", 1, 0, 189, {"breaking": ((512,), True)}), ("style", 1, 0, 0, False, 0, 1500, 0),
               ("text", b"W"), ("style", 0, 0, 0, False, 0, 1000, 0), ("text", even[:900]), ("end",)]
    # The same, large enough to be dropped: the one character before the
    # style changes is the capital, and it stands beside two lines that are
    # 2 * 54 + 16 = 124 narrower.
    things += [("block", 1, 0, 189, {"breaking": ((512,), True)}), ("style", 0, 0, 0, False, 0, 3000, 0),
               ("text", b"W"), ("style", 0, 0, 0, False, 0, 1000, 0), ("text", even[:900]), ("end",)]
    # List items with a marker of each kind that CSS writes other than in
    # decimal digits, at numbers where CSS writes the marker differently.
    for kind, number in ((8, 1994), (9, 3888), (7, 27), (6, 0), (5, 7), (9, 4000), (2, 1), (3, 9)):
        things += plain(3, 189, b"An item.", {"marker": ((kind, number), False)})
    # An item nested directly in items: the markers of the outer items too,
    # with the one that is none left out, and one in an item whose own marker
    # is none.
    things += plain(3, 189, b"A nested item.", {"marker": ((2, 1, 4, 3, 0, 320, 0, 0, 7, 0, 0, 0, 8, 12, 0, 640, 0),
                                                           False)})
    things += plain(3, 189, b"An item.", {"marker": ((0, 1, 1, 2, 64, 0, 0), True)})
    # Blocks that the book centers, with a width and `auto` for both side
    # margins (bit 0x40 of breaking): one at 75% of the page and one at 50%.
    for share in (4800, 3200):
        things += plain(1, 189, even[:900], {"breaking": ((64,), True), "width": ((0, 0, share), True)})
    # A drop cap that is a picture. Picture 11 is 40 pixels wide and high, two and a half times a book's text
    # size, so it stands beside two lines and is as high as both: 40 pixels, and as wide, which is 160 quarters.
    # With the 16 between it and the text, the two lines are 176 narrower and hold nine words.
    nothing = (0, 0, 0)
    things += [("block", 1, 0, 189, dropped), ("picture", 11, 1, nothing, nothing, b"A"), ("text", even[:1600]),
               ("end",)]
    # The same in a block that is a picture: its lines are as high as text.
    things += [("block", 4, 0, 189, dropped), ("picture", 11, 1, nothing, nothing, b"A"), ("text", even[:1600]),
               ("end",)]
    # Declared 5 em high, it stands beside three lines, 60 pixels high and wide: 256 narrower.
    things += [("block", 1, 0, 189, dropped), ("picture", 11, 1, nothing, (320, 0, 0), b"A"), ("text", even[:1600]),
               ("end",)]
    # Not dropped: declared 16 pixels wide, a small picture in its line; picture 7, wider than a capital; a picture
    # whose size the chapter does not record; and one in a block whose record states no drop cap.
    things += [("block", 1, 0, 189, dropped), ("picture", 11, 1, (0, 128, 0), nothing, b"A"), ("text", even[:900]),
               ("end",)]
    things += [("block", 1, 0, 189, dropped), ("picture", 7, 1, nothing, nothing, b"A"), ("text", even[:900]), ("end",)]
    things += [("block", 1, 0, 189, dropped), ("picture", 12, 1, nothing, nothing, b"A"), ("text", even[:900]),
               ("end",)]
    things += [("block", 1, 0, 189, {}), ("picture", 11, 1, nothing, nothing, b"A"), ("text", even[:900]), ("end",)]
    # A block that is a picture, whose record states a drop cap and whose picture is too wide to be one: its first
    # line is as high as the picture.
    things += [("block", 4, 0, 189, dropped), ("picture", 7, 0, nothing, nothing, b"wide"), ("end",)]
    # Two small pictures among the words, and nine large ones, of which the ninth stays among the words.
    things += [("block", 1, 0, 189, {}), ("text", b"Small pictures "), ("picture", 13, 1, nothing, nothing, b"x"),
               ("text", b" in "), ("picture", 14, 1, nothing, nothing, b"y"), ("text", b" a line."), ("end",)]
    things += [("block", 1, 0, 189, {})]
    for _ in range(9):
        things += [("text", b"Nine "), ("picture", 7, 1, nothing, nothing, b""), ("text", b" ")]
    things += [("text", b"large."), ("end",)]
    # Paragraphs of one line, each kept with the one before it; and one that both it and the block before keep.
    for at in range(3):
        things += plain(1, 189, b"Kept with the line before.", {"breaking": ((0x800,), at == 1)})
    things += plain(1, 189, b"Kept with what follows.", {"breaking": ((2,), True)})
    things += plain(1, 189, b"Kept with what is before.", {"breaking": ((0x800,), True)})
    # A block whose white space is kept as written: lines that begin with spaces and with a tab, a line of nothing
    # but spaces, one that begins further in than half the line, and one whose only word is almost as wide as a line.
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
    # 1,760 quarters hold ten words and nine spaces (1,602) and not eleven.
    expect([len(line["text"].split()) for line in by_block(0)[:-1]] == [10] * 39, "bn-pages does not set ten words of "
           "one width to a line")
    # Margins of 40 pixels and of an em plus a tenth of the page: 160 and
    # 240 quarters less.
    expect(blocks[1]["rest"] == 1360 and all(len(line["text"].split()) == 8 for line in by_block(1)[:-1]),
           f"a block with margins has lines {blocks[1]['rest']} wide")
    # An indent of 200 quarters leaves the first line room for nine.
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
    # 2,000 by 1,000 on a page 440 wide is 220 high; 300 as declared; 100
    # where nothing is known; and no higher than the page.
    expect([by_block(number)[0]["height"] for number in (9, 10, 11, 12)] == [220, 300, 100, 760], "pictures' heights: "
           f"{[by_block(number)[0]['height'] for number in (9, 10, 11, 12)]}")
    expect(by_block(9)[0]["text"] == bytes([PICTURE]), "a picture that stands by itself is not one character")
    # A picture among words as large as that one stands on a line of its own,
    # as high as itself, between the words before it and those after it; and
    # the runs after it are in the made-up face's second, fourth and third
    # styles.
    among = by_block(13)
    expect([line["text"] for line in among[:2]] == [b"Words, then", bytes([PICTURE])] and among[1]["picture"] and
           among[1]["height"] == 220 and sorted(set(blocks[13]["styles"])) == [0, 1, 2, 3],
           f"bn-pages lays out a picture among words wrongly: {among[:3]}")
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
    # An em of the reader's 16 pixels is 64 quarters: 192 less in all, and
    # 1,568 hold nine words (1,440) and not ten.
    expect(blocks[20]["rest"] == 1568 and all(len(line["text"].split()) == 9 for line in by_block(20)[:-1]),
           f"a margin in em uses the reader's text size, whatever the block's: lines are {blocks[20]['rest']} wide")
    # A capital beside three lines of nine words, the first of which begins
    # with it; and lines of ten words below it.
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
    # A centered block at 75% of the page's 1,760 quarters is 1,320 wide and
    # 220 in from each side, and its lines hold eight words. One at 50% would
    # be 440 in from each side, but the limit of a fifth of the page holds it
    # to 352, so its lines are 1,056 wide and hold six.
    # Small pictures among the words, each in a style that stands for its width: 14 pixels, as the book shows it;
    # and 7, for a picture 10 by 28 held to the line's 20. Of nine large pictures, the ninth stays among the words,
    # held to the line's height: 2,000 by 1,000 becomes 40 by 20.
    small = next(number for number, block in enumerate(blocks) if block["characters"].startswith(b"Small pictures"))
    styles = [style for byte, style in zip(blocks[small]["characters"], blocks[small]["styles"]) if byte == PICTURE]
    expect(styles == [PICTURE_STYLE + 56, PICTURE_STYLE + 28] and len(by_block(small)) == 1 and
           not by_block(small)[0]["picture"], f"small pictures among the words: {styles}, {by_block(small)}")
    nine = small + 1
    styles = [style for byte, style in zip(blocks[nine]["characters"], blocks[nine]["styles"]) if byte == PICTURE]
    expect(sum(1 for line in by_block(nine) if line["picture"]) == 8 and styles[8] == PICTURE_STYLE + 160 and
           by_block(nine)[-1]["text"].startswith(b"Nine " + bytes([PICTURE])), "the ninth large picture among the "
           f"words: {styles}, {[line['text'] for line in by_block(nine)]}")
    # The three blocks after it are kept with the one before by their own records, the next by nobody's, and the last
    # of the five by its own and by that of the block before.
    expect([by_block(nine + after)[0]["keep"] for after in range(1, 6)] == [True, True, True, False, True],
           "bn-pages does not keep a block's first line with the line before it where the block's record says so")
    # A space is 18, a tab reaches to 144, half the line is 880, and a word of 1,584 leaves 176 of 1,760.
    listing = next(number for number, block in enumerate(blocks) if block["characters"].startswith(b"  if a:"))
    expect([(line["indent"], line["text"][:5]) for line in by_block(listing)] ==
           [(36, b"if a:"), (72, b"b = 1"), (144, b"c = 2"), (0, b""), (880, b"d"), (176, b"abcda"), (0, b"e")],
           f"a block that keeps its spaces: {[(line['indent'], line['text']) for line in by_block(listing)]}")
    centered = [number for number, block in enumerate(blocks) if "width" in block["style"]]
    expect([(blocks[number]["left"], blocks[number]["rest"]) for number in centered] == [(220, 1320), (352, 1056)],
           f"centered blocks: {[(blocks[number]['left'], blocks[number]['rest']) for number in centered]}")
    expect([sorted({len(line["text"].split()) for line in by_block(number)[:-1]}) for number in centered] == [[8], [6]],
           f"the lines of centered blocks: {[[line['text'] for line in by_block(number)] for number in centered]}")
    # A picture that is a drop cap: beside two lines of nine words, the first of which begins with it, and three
    # where the book shows it larger; and the pictures that are not dropped.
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
    # A small picture that is not a drop cap stays in its line, and so does one whose size the chapter does not
    # record; one wider than a capital, or as high as a capital of two lines, stands on a line of its own.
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

        # The table of contents of the book: an entry that names a place.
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

        # The last has one block more than bn-pages keeps laid out at a time,
        # so a walk of it drops blocks while their lines are in use.
        chapters = {0: with_listings(with_tables(with_capitals(segment_tool.make_chapter(11, 40, [b"fr"], True), 1),
                                                 4), 6),
                    1: particular_chapter(),
                    3: with_listings(with_tables(with_capitals(segment_tool.make_chapter(12, 257, [], False), 2), 5),
                                     7)}
        # The chapter the entry leads to has a block with the id it names.
        led_to = with_capitals(segment_tool.make_chapter(13, 30, [], False), 3)
        ends = [index for index, thing in enumerate(led_to["things"]) if thing[0] == "end"]
        led_to["things"][ends[20] + 1:ends[20] + 1] = [("id", fragment)]
        chapters[document] = led_to
        for number, chapter in chapters.items():
            write(number, segment_tool.with_starts(chapter))

        checked = set_lines = 0
        figures = [[0, 0], [0, 0], [0, 0]]
        # Blocks marked as beginning with a drop cap, those whose capital is dropped, and those whose capital is
        # a picture.
        capitals = [0, 0, 0]
        inlines = [0, 0]  # Pictures among the words drawn in their lines, and those of them in cells.
        indented = [0, 0]  # Lines that begin further in by their spaces, and those of them in cells.
        rows = [0, 0]  # Rows laid out side by side, and those of more than one line.
        long_words: list[int] = []  # Rows laid out in order that hold a word too wide for its cell.
        for number, chapter in chapters.items():
            # On the smaller page, no limit applies to a book's spacing.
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

        expect(inlines[0] >= 20 and inlines[1] >= 2, f"only {inlines[0]} pictures among the words are drawn in their "
               f"lines in the chapters that this test writes, {inlines[1]} of them in cells")
        expect(indented[0] >= 50 and indented[1] >= 5, f"only {indented[0]} lines begin further in by their spaces in "
               f"the chapters that this test writes, {indented[1]} of them in cells")
        # The whole book: every chapter that was imported, and no other.
        ran = run(tool, "walk", bundle, *spacing(LIMITS))
        expect(capitals[1] >= 6 and capitals[2] >= 6, f"only {capitals[1]} capitals are dropped in the chapters that "
               f"this test writes, {capitals[2]} of them pictures")
        expect(ran.returncode == 0 and ran.stdout.startswith(
            b"drop caps laid out %d, of %d blocks whose records state that they begin with one\nchapters 4, pages "
            % (capitals[1], capitals[0])),
               f"bn-pages walk of the book: {ran.returncode} {ran.stdout[:120]!r} {ran.stderr!r}; the chapters drop "
               f"{capitals[1]} capitals of {capitals[0]}")

        # The whole book in three ways, as the pages check walks one.
        ran = run(tool, "figures", bundle, *spacing(LIMITS))
        said = ran.stdout.decode().split("\n")
        expect(ran.returncode == 0 and len(said) == 5 and said[0].startswith("chapters 4 of "),
               f"bn-pages figures: {ran.returncode} {ran.stdout!r} {ran.stderr!r}")
        for name, (pages, on_them), line in zip(("down", "up", "entered"), figures, said[1:4]):
            expect(re.fullmatch(f"{name}: pages {pages}, lines {on_them}, checksum [0-9a-f]{{8}}", line) is not None,
                   f"bn-pages figures prints {line!r}, and the script computes {pages} pages of {on_them} lines")
        checked += sum(pages for pages, _ in figures)

        check_full_pages(tool, bundle, chapters)

        # Rows laid out side by side, and some of more than one line.
        expect(rows[0] >= 10 and rows[1] >= 4, f"only {rows[0]} rows are laid out side by side in the chapters that "
               f"this test writes, {rows[1]} of them of more than one line")
        expect(sum(long_words) >= 2, f"only {sum(long_words)} rows are laid out in order for a word too wide for its "
               "cell in the chapters that this test writes")

        # The entry of the table of contents: the page entered at its id.
        what = "the chapter an entry leads to"
        printed = lines_printed(tool, bundle, document, spacing(LIMITS))
        blocks = settled(tool, bundle, document, led_to, printed, 1760, 760, what)
        units = units_of(check_lines(what, printed, blocks), blocks)
        block = next(number for number, made in enumerate(blocks) if any(name == fragment for name, _ in made["ids"]))
        began = holding(units, unit_holding(units, block, 0), 760)
        got = page_printed(run(tool, "contents", bundle, entry, *spacing(LIMITS)), "contents")
        same_page(f"entry {entry} of the table of contents", got, units, began, down(units, began, 760), "down",
                  document)
        # An entry whose chapter has no such place leads to the chapter's start.
        other = next((number for number, found in enumerate(entries)
                      if found[0] == document and found[1] and found[1] != fragment), None)
        if other is not None:
            got = page_printed(run(tool, "contents", bundle, other, *spacing(LIMITS)), "contents")
            same_page("an entry that names a place the chapter has not", got, units, 0, down(units, 0, 760), "down",
                      document)

        # Above a chapter's first line is the last page of the nearest
        # earlier chapter that has been imported: chapter 2 has not.
        blocks = blocks_of(chapters[1], 1760, 760)
        before = units_of(check_lines("chapter 1", lines_printed(tool, bundle, 1, spacing(LIMITS)), blocks), blocks)
        began = up(before, len(before), 760)
        got = page_printed(run(tool, "back", bundle, 3, 0, 0, *spacing(LIMITS)), "back from a chapter's first line")
        same_page("the page above chapter 3's first line", got, before, began,
                  down(before, began, 760) if before[began]["starts"] else len(before),
                  "down" if before[began]["starts"] else "up", 1)
        expect(page_printed(run(tool, "back", bundle, 0, 0, 0), "back from the book's first line") is None,
               "bn-pages prints a page above the book's first line")

        # A saved place is found again after its chapter is rewritten: the
        # page is the same, line for line.
        place = ["page", bundle, 3, "source", blocks_of(chapters[3], 1760, 760)[100]["source"], 7]
        first = run(tool, *place).stdout
        write(3, chapters[3])
        expect(first and run(tool, *place).stdout == first, "bn-pages does not find a saved place again after its "
               "chapter is rewritten")

        # The tool reports what it cannot do.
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
