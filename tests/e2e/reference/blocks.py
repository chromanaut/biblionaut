"""A second way of finding a document's blocks (epub/document_blocks.h).

The firmware's code walks through a document once, keeps a little of each open element, and reports what it knows
about each block when the block begins. This module instead keeps the whole document, with each element's style as the
second computation of element styles has it (styles.py). It flattens the document into one list of positions (each
element's opening and closing, each piece of text, each line end, rule and picture) and answers every question from
that list. Two things are in one block if no block element opens or closes between them. The space above a block is
computed from the margins between it and the block before. An item's first block is found by searching all of the
blocks.
"""

from __future__ import annotations

import bisect
import re

from . import css
from .styles import BITS, BULLETED, NUMBERED, Styles, Text, as_part, book, length_text

BLANK = " \t\n\r\f"
# The elements that end a line or mark where one may end: whatever display a book sets for them, they are neither
# blocks, list items nor floated.
BREAKS = {"br", "wbr"}
KINDS = ("paragraphs", "headings", "list_items", "rules", "cells")
KIND_NAMES = ("paragraph", "heading", "list-item", "rule", "table-cell")
WHOLE_NUMBER = re.compile(r"^[+-]?[0-9]{1,9}$")
MOST_OPEN_TABLES = 4      # Nested tables that are tracked,
MOST_TABLE_COLUMNS = 64   # and the columns of each over which rowspans are tracked.
MOST_COUNTED_LISTS = 16   # Reversed lists with no `start` whose items are counted.
MOST_OUTER_MARKERS = 3    # The markers of outer items that a block keeps.
NOTHING = (0, 0, 0)


def name_of(element) -> str:
    return css.lower(element.name)


def is_picture(element) -> bool:
    """Whether an element is a picture: an `img`, or an SVG `image` with or without a prefix, ignoring case."""
    return name_of(element) == "img" or css.lower(element.name.rpartition(":")[2]) == "image"


def is_drawing(element) -> bool:
    """Whether an element is a drawing: an `svg`, with or without a prefix, ignoring case."""
    return css.lower(element.name.rpartition(":")[2]) == "svg"


def is_note(element) -> bool:
    """Whether the book marks an element as a note: a prefixed `type` with the word `footnote`, `endnote` or
    `rearnote`, or a `role` with the word `doc-footnote` or `doc-endnote`, words compared as written."""
    for name, value in element.attributes.items():
        words = set(re.split("[ \t\n\r]+", value))
        if ":" in name and name.rpartition(":")[2] == "type" and words & {"footnote", "endnote", "rearnote"}:
            return True
        if name == "role" and words & {"doc-footnote", "doc-endnote"}:
            return True
    return False


def blockish(element) -> bool:
    """Whether an element begins and ends blocks: a `br` or a `wbr` never does, and an `hr` always."""
    name = name_of(element)
    return name not in BREAKS and (element.came["display"] != "inline" or name == "hr")


def marker_of(item) -> tuple[str, bool]:
    """The marker of an item, and whether it is the book's: none where the book hides the item's text."""
    lines = item.came["lines"]
    return (lines.marker, lines.marker_from_book) if item.came["shows_text"] else ("none", True)


def plus(a: tuple, b: tuple) -> tuple:
    return tuple(as_part(x + y) for x, y in zip(a, b))


def minus(a: tuple, b: tuple) -> tuple:
    return tuple(as_part(x - y) for x, y in zip(a, b))


def measure(length: tuple) -> int:
    """A length's value with 16 pixels to the em and a page 30 em wide, in 320ths of a pixel."""
    return length[0] * 80 + length[1] * 40 + length[2] * 24


def added_height(element) -> tuple | None:
    """The height that an element adds to the space where it closes with nothing in it, or None. A percentage adds
    none: it is `auto`, as the element is in nothing whose height is known."""
    height = element.came["sizes"].get("height")
    return None if height is None or height[2] else height


def is_centred(element) -> bool:
    """Whether an element has a width, and `auto` for both side margins."""
    return "width" in element.came["sizes"] and element.came["auto"][1] and element.came["auto"][3]


def style_key(text) -> tuple:
    return (text.size, text.size_from_book, frozenset(text.bits), frozenset(text.from_book), text.family,
            text.family_from_book, text.language, text.transform, text.letter_spacing)


def style_text(text, languages: list[str]) -> str:
    parts = []
    if text.size != 1000 or text.size_from_book:
        parts.append(f"size {text.size}{book(text.size_from_book)}")
    if text.bits:
        parts.append("text " + " ".join(bit for bit in BITS if bit in text.bits))
    if text.from_book:
        parts.append("text-book " + " ".join(bit for bit in BITS if bit in text.from_book))
    if text.family != "unset" or text.family_from_book:
        parts.append(f"family {text.family}{book(text.family_from_book)}")
    if text.language:
        parts.append("language " + languages[text.language - 1])
    if text.transform != "none":
        parts.append("transform " + text.transform)
    if text.letter_spacing:
        parts.append(f"letter-spacing {text.letter_spacing}")
    return "; ".join(parts) or "plain"


class Space:
    """The space between one block and the next: the margins that adjoin there, and what separates them."""

    def __init__(self) -> None:
        self.total, self.from_book = NOTHING, False
        self.above = self.below = None  # (measure, the margin, whether it is the book's)
        self.nothing_from_book = False

    def join(self, margin: tuple, from_book: bool) -> None:
        size = measure(margin)
        if size == 0:
            self.nothing_from_book = self.nothing_from_book or from_book
        elif size > 0 and (self.above is None or size > self.above[0]):
            self.above = (size, margin, from_book)
        elif size < 0 and (self.below is None or size < self.below[0]):
            self.below = (size, margin, from_book)

    def settle(self) -> None:
        if self.above is None and self.below is None:
            self.from_book = self.from_book or self.nothing_from_book
        for winner in (self.above, self.below):
            if winner is not None:
                self.total = plus(self.total, winner[1])
                self.from_book = self.from_book or winner[2]
        self.above = self.below = None
        self.nothing_from_book = False

    def add(self, length: tuple, from_book: bool) -> None:
        self.settle()
        self.total = plus(self.total, length)
        self.from_book = self.from_book or from_book


class Blocks:
    """The blocks of a document, as the lines the tool prints."""

    def __init__(self, sheets: list[bytes], document: bytes, known: list, entity=None,
                 language: str | None = None, closed_at: int | None = None) -> None:
        # Given the book's language, the quotation marks that elements generate are text (Styles).
        self.styles = Styles(sheets, document, known, entity, language, closed_at)
        # Each block's record as values, in the blocks' order, for the tests that build on them.
        self.facts: list[dict] = []
        # Every position in the document, in order: (its kind, the element or None, the elements open there from the
        # outermost in, the text or None). An element whose display is none, and everything inside it, is left out,
        # and so are the text and the pictures that the book hides in another way, and the text, the line ends and
        # the rules inside a drawing. A `br` that is hidden is a `hidden br`, which begins no block. An item with
        # nothing in it has an `empty` place just before it closes, unless its marker is none or it is inside a
        # drawing.
        self.places: list[tuple] = []
        self.opens_at: dict[int, int] = {}
        self.closes_at: dict[int, int] = {}
        self.drawings_left_out = 0
        for element in self.styles.root:
            self.lay_out(element, ())

        places = self.places
        self.bounds = [at for at, place in enumerate(places) if place[0] in ("open", "close") and blockish(place[1])]
        leaves = [at for at, place in enumerate(places)
                  if place[0] in ("br", "rule", "picture", "empty") or (place[0] == "text" and place[3].strip(BLANK))]
        self.leaves = leaves
        # The blocks, each as the positions of its content: two are in one block if no bound lies between them.
        self.blocks: list[list[int]] = []
        self.first_of_stretch: dict[int, int] = {}
        for at in leaves:
            stretch = self.stretch(at)
            if stretch in self.first_of_stretch:
                self.blocks[-1].append(at)
            else:
                self.first_of_stretch[stretch] = at
                self.blocks.append([at])

        self.number_items()
        self.place_cells()
        self.counts = {"blocks": len(self.blocks), **{kind: 0 for kind in KINDS},
                       "line_ends": sum(1 for at, place in enumerate(places) if place[0] in ("br", "empty") or
                                        (place[0] == "hidden br" and self.block_open_at(at))),
                       "pictures": sum(1 for place in places if place[0] == "picture"), "markers": 0,
                       "first_letters": 0, "floated_letters": 0, "begin_floated": 0, "floated": 0, "notes": 0,
                       "centered": 0, "in_cells": 0, "tables_left_out": self.tables_left_out,
                       "lists_left_out": self.lists_left_out, "drawings_left_out": self.drawings_left_out,
                       "markers_left_out": 0}
        self.lines = self.tell()

    def lay_out(self, element, around: tuple, drawing: dict | None = None) -> None:
        """Appends the places of an element and of everything inside it. `drawing` is the outermost drawing the
        element is in: whether something inside it was left out, and whether a picture was shown."""
        if element.came["display"] == "none":
            return
        inside = around + (element,)
        self.opens_at[id(element)] = len(self.places)
        self.places.append(("open", element, around, None))
        name = name_of(element)
        shows_text, shows_pictures = element.came["shows_text"], element.came["shows_pictures"]
        if name in ("br", "hr") and drawing is not None:
            drawing["left out"] = drawing["left out"] or (shows_text if name == "br" else shows_pictures)
        elif name == "br":
            self.places.append(("br" if shows_text else "hidden br", element, inside, None))
        elif name == "hr":
            self.places.append(("rule", element, inside, None))
        if is_picture(element) and shows_pictures:
            self.places.append(("picture", element, inside, None))
            if drawing is not None:
                drawing["pictured"] = True
        own = drawing
        if own is None and is_drawing(element):
            own = {"left out": False, "pictured": False}
        for part in element.content:
            if isinstance(part, str):
                if not shows_text:
                    continue
                if own is None:
                    self.places.append(("text", None, inside, part))
                elif part.strip(BLANK):
                    own["left out"] = True
            else:
                self.lay_out(part, inside, own)
        # An item in which no block other than a rule began is a block of one empty line, to show its marker; but an
        # `hr` that is itself an item is a rule. A drawing that is itself an item has ended where it closes.
        if drawing is None and self.is_item(element) and name_of(element) != "hr" and \
                marker_of(element)[0] != "none" and not self.text_begins_after(self.opens_at[id(element)]):
            self.places.append(("empty", element, inside, None))
        self.closes_at[id(element)] = len(self.places)
        self.places.append(("close", element, around, None))
        if drawing is None and own is not None and (own["left out"] or (shows_pictures and not own["pictured"])):
            self.drawings_left_out += 1

    def text_begins_after(self, opened: int) -> bool:
        """Whether a block other than a rule begins among the places after `opened`: whether the first of them in
        some stretch between bounds is not a rule. What follows a rule in its stretch is part of the rule."""
        first = None
        for what, element, _, text in self.places[opened + 1:]:
            if what in ("open", "close") and blockish(element):
                first = None
            elif first is None and (what in ("br", "rule", "picture", "empty") or
                                    (what == "text" and text.strip(BLANK))):
                first = what
                if what != "rule":
                    return True
        return False

    def stretch(self, at: int) -> int:
        """Which stretch between bounds a place is in."""
        return bisect.bisect_left(self.bounds, at)

    def block_open_at(self, at: int) -> bool:
        """Whether a block has begun, and not ended, where this place is."""
        first = self.first_of_stretch.get(self.stretch(at))
        return first is not None and first < at

    def number_items(self) -> None:
        """Each item's number: the next number in its list, or its own `value`. A reversed `ol` counts down, from its
        `start`, or from how many items it has; but of those with no `start`, only the first MOST_COUNTED_LISTS have
        that count, and the others count up from 1."""
        self.numbers: dict[int, int] = {}
        next_of: dict[int, int] = {}
        counting_down: set[int] = set()
        self.lists_left_out = 0
        counted = 0

        def list_of(around: tuple):
            """The list that an item belongs to: the innermost one around it."""
            lists = [outer for outer in around if name_of(outer) in BULLETED | NUMBERED]
            return lists[-1] if lists else None

        items: dict[int, int] = {}
        for what, element, around, _ in self.places:
            if what == "open" and self.is_item(element) and list_of(around) is not None:
                items[id(list_of(around))] = items.get(id(list_of(around)), 0) + 1

        for what, element, around, _ in self.places:
            if what != "open":
                continue

            def asked(attribute: str):
                text = element.attributes.get(attribute, "")
                return int(text) if WHOLE_NUMBER.match(text) else None

            if name_of(element) in BULLETED | NUMBERED:
                start = asked("start")
                next_of[id(element)] = 1 if start is None else start
                if name_of(element) == "ol" and "reversed" in element.attributes:
                    if start is not None:
                        counting_down.add(id(element))
                    elif counted < MOST_COUNTED_LISTS:
                        counted += 1
                        next_of[id(element)] = items.get(id(element), 0)
                        counting_down.add(id(element))
                    else:
                        self.lists_left_out += 1
            elif self.is_item(element):
                owner = list_of(around)
                value = asked("value")
                number = value if value is not None else next_of[id(owner)] if owner is not None else 1
                self.numbers[id(element)] = number
                if owner is not None:
                    following = number - 1 if id(owner) in counting_down else number + 1
                    next_of[id(owner)] = max(min(following, 2**31 - 1), -2**31)

    def place_cells(self) -> None:
        """Where each cell is in its table, as HTML lays out a table. Tables are numbered in the order they open,
        and so are the rows of each. A cell's column is the first in its row that no rowspan of a cell in a row
        above occupies, and a row group ends the rowspans before it. Records (table, row, column, rowspan, colspan,
        header, depth) for each cell (a `td` or `th` that is a block) of a table that is tracked."""
        self.cells: dict[int, tuple] = {}
        self.tables_left_out = 0
        tables: list[dict] = []
        untracked = None  # The open table that is nested too deeply to be tracked.
        begun = 0

        def span(element, name: str) -> int:
            text = element.attributes.get(name, "")
            if not WHOLE_NUMBER.match(text) or int(text) < 1:
                return 1
            return min(int(text), 255)

        def begin_row(table: dict) -> None:
            table["rows"] = min(table["rows"] + 1, 65536)
            table["next"] = 0

        for what, element, _, _ in self.places:
            if what not in ("open", "close"):
                continue
            name = name_of(element)
            if untracked is not None:
                if what == "close" and element is untracked:
                    untracked = None
                continue
            if what == "close":
                if not tables:
                    continue
                table = tables[-1]
                if table["cell"] is element:
                    table["cell"] = None
                elif table["group"] is element:
                    table["held"] = [0] * MOST_TABLE_COLUMNS
                    table["group"] = None
                elif table["element"] is element:
                    tables.pop()
                continue
            if name == "table":
                if len(tables) == MOST_OPEN_TABLES:
                    untracked = element
                    self.tables_left_out += 1
                    continue
                tables.append({"number": min(begun, 65535), "rows": 0, "next": 0, "held": [0] * MOST_TABLE_COLUMNS,
                               "element": element, "group": None, "cell": None})
                begun = min(begun + 1, 65536)
                continue
            if not tables:
                continue
            table = tables[-1]
            if name in ("thead", "tbody", "tfoot"):
                table["held"] = [0] * MOST_TABLE_COLUMNS
                table["group"] = element
            elif name == "tr":
                begin_row(table)
            elif name in ("td", "th") and blockish(element) and table["cell"] is None:
                if table["rows"] == 0:
                    begin_row(table)
                row = table["rows"] - 1
                column = table["next"]
                while column < MOST_TABLE_COLUMNS and table["held"][column] > row:
                    column += 1
                rows, columns = span(element, "rowspan"), span(element, "colspan")
                for at in range(column, min(column + columns, MOST_TABLE_COLUMNS)):
                    table["held"][at] = max(table["held"][at], min(row + rows, 65535))
                if rows > 1 and column + columns > MOST_TABLE_COLUMNS:
                    self.tables_left_out += 1
                table["next"] = min(column + columns, 65536)
                table["cell"] = element
                self.cells[id(element)] = (table["number"], min(row, 65535), min(column, 65535), rows, columns,
                                           name == "th", len(tables))

    def is_item(self, element) -> bool:
        """Whether an element is a list item: by its display, whatever its name, but neither a list, a `br` nor a
        `wbr`."""
        return element.came["display"] == "list-item" and name_of(element) not in BULLETED | NUMBERED | BREAKS

    def is_cell(self, element) -> bool:
        return name_of(element) in ("td", "th") and blockish(element)

    def has_something_in_it(self, element) -> bool:
        """Whether a block began inside an element, or a height was added inside it for an empty element."""
        opened, closed = self.opens_at[id(element)], self.closes_at[id(element)]
        at = bisect.bisect_right(self.leaves, opened)
        if at < len(self.leaves) and self.leaves[at] < closed:
            return True
        return any(place[0] == "close" and blockish(place[1]) and added_height(place[1]) is not None and
                   not self.has_something_in_it(place[1]) for place in self.places[opened + 1:closed])

    def space_between(self, after: int, before: int) -> Space:
        space = Space()
        for what, element, _, _ in self.places[after + 1:before]:
            if what not in ("open", "close") or not blockish(element):
                continue
            came = element.came
            if what == "open":
                space.join(came["space"]["margin"][0], came["from_book"]["margin"][0])
                if any(came["space"]["padding"][0]):
                    space.add(came["space"]["padding"][0], came["from_book"]["padding"][0])
            else:
                if added_height(element) is not None and not self.has_something_in_it(element):
                    space.add(added_height(element), True)
                if any(came["space"]["padding"][2]):
                    space.add(came["space"]["padding"][2], came["from_book"]["padding"][2])
                space.join(came["space"]["margin"][2], came["from_book"]["margin"][2])
        space.settle()
        return space

    def reaches(self, blocks_around: list) -> list[tuple]:
        """For each of the block elements around a block, from the outermost: how far in from the page's sides its
        content stands, as {"left": (length, whether any of it is the book's), "right": ...}. That is the margins and
        the padding of it and of every one outside it; and, for what is inside a centered element whose width is a
        percentage, half of what the page has left beside that width. Nothing in a table has the last."""
        total = {"left": (NOTHING, False), "right": (NOTHING, False)}
        out = []
        in_table = False
        outer = None
        for element in blocks_around:
            came = element.came
            in_table = in_table or name_of(element) == "table"
            beside = NOTHING
            if outer is not None and is_centred(outer) and not in_table:
                width = outer.came["sizes"]["width"]
                rest = minus(minus(minus((0, 0, 100 * 64), width), total["left"][0]), total["right"][0])
                if width[:2] == (0, 0) and measure(rest) > 0:
                    beside = tuple(int(part / 2) for part in rest)
            total = {word: (plus(plus(plus(total[word][0], beside), came["space"]["margin"][side]),
                                 came["space"]["padding"][side]),
                            total[word][1] or any(beside) or came["from_book"]["margin"][side] or
                            came["from_book"]["padding"][side])
                     for side, word in ((3, "left"), (1, "right"))}
            out.append(total)
            outer = element
        return out

    def kept_with_previous(self, before: int, first: int) -> tuple[bool, bool]:
        """Whether no page may end between the block that begins at `first` and the one before it, which began at
        `before`, and whether the book says so. The record of the block before says it itself where the innermost
        block element around that block is kept with what follows."""
        if before < 0:
            return False, False
        around, around_before = ([element for element in self.places[at][2] if blockish(element)]
                                 for at in (first, before))
        if around_before and around_before[-1].came["keep"]:
            return False, False
        both = [element for element in around if any(element is other for other in around_before)]
        closed = [element for element in around_before if not any(element is other for other in both)]
        opened = [element for element in around if not any(element is other for other in both)]
        reasons = [True for element in both if element.came["keep_together"]] + \
            [True for element in opened if element.came["keep_before"]] + \
            [element.came["keep_from_book"] for element in closed if element.came["keep"]]
        return bool(reasons), any(reasons)

    def record(self, number: int, last_begun: int, last_of_text: int) -> tuple[list[str], object]:
        """The lines for a block as it begins, and the floated element its text begins in, if any. `last_begun`
        is where the block before it began, and `last_of_text` where the last one that is not a rule did."""
        places, counts = self.places, self.counts
        first = self.blocks[number][0]
        what, _, around, _ = places[first]
        rule = what == "rule"
        blocks_around = [element for element in around if blockish(element)]
        container = blocks_around[-1] if blocks_around else None

        # Its kind, and the item whose marker it carries, from every item and cell whose first block it is; and,
        # from the nearest outward, the other such items whose marker is not none.
        kind, level, item, outer_items = "paragraph", 0, None, []
        if rule:
            kind = "rule"
        else:
            named = False
            for element in reversed(around):
                name = name_of(element)
                awaits = self.first_blocks.get(id(element)) == number
                if not named and re.fullmatch("h[1-6]", name):
                    kind, level, named = "heading", int(name[1]), True
                if self.is_item(element) and awaits:
                    if not named:
                        kind, named = "list-item", True
                    if item is None:
                        item = element
                    elif marker_of(element)[0] != "none":
                        outer_items.append(element)
                if self.is_cell(element) and awaits and not named:
                    kind, named = "table-cell", True
        counts[KINDS[KIND_NAMES.index(kind)]] += 1
        out = [f"B {kind}" + (f" {level}" if level else "")]

        # Its text's size is its container's, or where that is zero, which hides the container's own text, that of
        # what begins the block.
        size = Text()
        if container is not None:
            lines = container.came["lines"]
            size = container.came["text"] if container.came["text"].size else around[-1].came["text"]
            if lines.align != "unset" or lines.align_from_book:
                out.append(f"R align: {lines.align}{book(lines.align_from_book)}")
            if lines.right_to_left:
                out.append("R right-to-left")
            if lines.spaces_as_written:
                out.append("R spaces-as-written")
            if size.size != 1000 or size.size_from_book:
                out.append(f"R size: {size.size}{book(size.size_from_book)}")
            if lines.line_height is not None:
                how, much = lines.line_height
                out.append("R line-height: " + (f"x{much}" if how == "x" else length_text(much)) +
                           book(lines.line_height_from_book))
            elif lines.line_height_from_book:
                out.append("R line-height: normal book")
            if lines.indent is not None:
                out.append(f"R indent: {length_text(lines.indent)}{book(lines.indent_from_book)}")

        # At its sides.
        reaches = self.reaches(blocks_around)
        sides = reaches[-1] if reaches else {"left": (NOTHING, False), "right": (NOTHING, False)}
        for word in ("left", "right"):
            total, from_book = sides[word]
            if any(total) or from_book:
                out.append(f"R margin-{word}: {length_text(total)}{book(from_book)}")

        space = self.space_between(last_begun, first)
        if any(space.total) or space.from_book:
            out.append(f"R space-before: {length_text(space.total)}{book(space.from_book)}")
        breaks = any(blockish(element) and element.came["break_before" if opening == "open" else "break_after"]
                     for opening, element, _, _ in places[last_begun + 1:first] if opening in ("open", "close"))
        if breaks:
            out.append("R break-before")
        keep_before = self.kept_with_previous(last_begun, first)
        if keep_before[0]:
            out.append("R keep-with-previous" + book(keep_before[1]))
        together = any(element.came["keep_together"] for element in blocks_around)
        if container is not None:
            came = container.came
            if came["keep"] or came["keep_from_book"]:
                out.append(("R keep-with-next" if came["keep"] else "R keep-with-next: no") +
                           book(came["keep_from_book"]))
            if together:
                out.append("R keep-together")
        floated = any(element.came["floated"] for element in blocks_around)
        if floated:
            out.append("R floated")
            counts["floated"] += 1
        # A note's text: a block that begins inside an element marked as a note, inline elements among them.
        owner = next((element for element in reversed(around) if is_note(element)), None)
        note = owner is not None
        note_start = note and (not self.facts or self.facts[-1]["note_owner"] is not owner)
        if note:
            out.append("R note")
            counts["notes"] += 1
        centred = container is not None and is_centred(container)
        if centred:
            out.append("R centered: " + length_text(container.came["sizes"]["width"]))
            counts["centered"] += 1
        if rule:
            # A line for it if its `hr` has one along its top or its bottom.
            along = container.came["borders"]
            line, line_book = along["top"][0] or along["bottom"][0], along["top"][1] or along["bottom"][1]
            if line or line_book:
                out.append(("R rule-line" if line else "R rule-line: none") + book(line_book))
        quotes = min(255, sum(1 for element in blocks_around if name_of(element) == "blockquote"))
        if quotes:
            out.append(f"R quote-depth: {quotes}")
        if around and around[-1].came["lines"].lists:
            out.append(f"R list-depth: {around[-1].came['lines'].lists}")
        outer_markers = []
        if item is not None:
            marker, marker_from_book = marker_of(item)
            out.append(f"R marker: {marker} {self.numbers[id(item)]}{book(marker_from_book)}")
            counts["markers"] += 1
            # Each outer item's start side is as far out from the block's as the block elements inside that item
            # reach: the right side where the block's lines run from right to left.
            word = "right" if container.came["lines"].right_to_left else "left"
            for outer in outer_items[:MOST_OUTER_MARKERS]:
                reach = next(reach[word][0] for element, reach in zip(blocks_around, reaches) if element is outer)
                offset = minus(sides[word][0], reach)
                outer_markers.append((outer.came["lines"].marker, self.numbers[id(outer)], offset))
                out.append(f"R outer-marker: {outer.came['lines'].marker} {self.numbers[id(outer)]} "
                           f"{length_text(offset)}")
                counts["markers"] += 1
            counts["markers_left_out"] += max(0, len(outer_items) - MOST_OUTER_MARKERS)

        holder = None
        letter = None
        if not rule:
            # The first-letter style of the last element that has one and that opened after the previous block of
            # text began, if this block is inside that element.
            with_letter = [element for opening, element, _, _ in places[last_of_text + 1:first]
                           if opening == "open" and blockish(element) and element.came["letter"] is not None]
            if with_letter and self.closes_at[id(with_letter[-1])] > first:
                came = with_letter[-1].came
                letter = (came["letter"], came["letter_floated"])
                out.append(("R first-letter floated: " if came["letter_floated"] else "R first-letter: ") +
                           style_text(came["letter"], self.styles.languages))
                counts["first_letters"] += 1
                counts["floated_letters"] += 1 if came["letter_floated"] else 0
            # It begins floated if it begins inside an inline element that is floated and that opened where no block
            # was open.
            floats = [element for element in around
                      if not blockish(element) and name_of(element) not in BREAKS and element.came["floated"] and
                      not self.block_open_at(self.opens_at[id(element)])]
            if floats:
                out.append("R begins-floated")
                counts["begin_floated"] += 1
                holder = floats[0]
        # The cell it is in: the innermost tracked cell around it.
        cell = next((self.cells[id(element)] for element in reversed(around) if id(element) in self.cells), None)
        # And the outermost tracked cell's table and row, which determine where the block's row begins.
        outer = next((self.cells[id(element)][:2] for element in around if id(element) in self.cells), None)
        if cell is not None:
            table, row, column, rows, columns, header, depth = cell
            out.append(f"R cell: table {table} row {row} column {column} spans {rows}x{columns}"
                       f"{' header' if header else ''} depth {depth}")
            counts["in_cells"] += 1
        self.facts.append({"kind": kind, "level": level, "container": container, "sides": sides, "space": space,
                           "breaks": breaks, "keep_before": keep_before, "together": together, "floated": floated,
                           "size": (size.size, size.size_from_book),
                           "marker": marker_of(item) if item is not None else None,
                           "note": note, "note_owner": owner, "note_start": note_start,
                           "centred": centred, "quotes": quotes,
                           "lists": around[-1].came["lines"].lists if around else 0, "item": item,
                           "number": self.numbers[id(item)] if item is not None else 0,
                           "outer_markers": outer_markers, "letter": letter,
                           "holder": holder, "cell": cell, "outer": outer})
        return out, holder

    def tell(self) -> list[str]:
        places = self.places
        # For each item and cell, the first block of text that begins inside it.
        self.first_blocks: dict[int, int] = {}
        for number, block in enumerate(self.blocks):
            if places[block[0]][0] != "rule":
                for element in places[block[0]][2]:
                    self.first_blocks.setdefault(id(element), number)

        begins = {block[0]: number for number, block in enumerate(self.blocks)}
        ends = set()
        for block in self.blocks:
            at = bisect.bisect_right(self.bounds, block[-1])
            if at < len(self.bounds):
                ends.add(self.bounds[at])
        float_ends = set()
        # Where each block begins, where blocks end, and where the floated text that a block began with ends, for
        # the tests that build on them.
        self.begins, self.ends, self.float_ends = begins, ends, float_ends
        out: list[str] = []
        last_begun = last_of_text = -1
        style = None
        for at, (what, element, around, text) in enumerate(places):
            if at in ends:
                out.append("E")
            if at in begins:
                lines, holder = self.record(begins[at], last_begun, last_of_text)
                out.extend(lines)
                last_begun = at
                if what != "rule":
                    last_of_text = at
                # The floated text ends where its element closes, if the block is still open there.
                if holder is not None and self.stretch(self.closes_at[id(holder)]) == self.stretch(at):
                    float_ends.add(self.closes_at[id(holder)])
                style = None
            if what in ("br", "empty") or (what == "hidden br" and self.block_open_at(at)):
                out.append("L")
            elif what == "picture":
                out.append("P")
            elif what == "text" and (at in begins or self.block_open_at(at)):
                now = around[-1].came["text"]
                if style is None or style_key(now) != style:
                    out.append("S " + style_text(now, self.styles.languages))
                    style = style_key(now)
            elif what == "close" and at in float_ends:
                out.append("F")
        return out


def blocks_lines(sheets: list[bytes], document: bytes, known: list) -> tuple[list[bytes], int, dict, dict, int]:
    """What `bn-css cascade --blocks` prints for a document with these sheets; how many elements it has; the counts
    of its blocks and what was left out, by the names in the tool's summary line; and how many languages."""
    blocks = Blocks(sheets, document, known)
    lines = [line.translate(css.ESCAPES).encode("latin-1") for line in blocks.lines]
    return lines, blocks.styles.elements, blocks.counts, blocks.styles.left_out, len(blocks.styles.languages)
