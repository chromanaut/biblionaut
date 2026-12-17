#!/usr/bin/env python3
"""End-to-end check of `bn-bundle import`, and through it of the chapter importer, run by CTest.

The tool imports the chapters of a book into its bundle with the code the firmware imports with
(epub/chapter_import.h), and `bn-bundle chapter` prints what a chapter's segment then holds. This script works out
each chapter a second way, in Python, and the two must agree line for line.

The firmware's code reads a document once. It passes the segment writer each piece of text as it arrives, and
holds back only a space, a few bytes of white space and a block's first characters. This script instead keeps the
whole document, as the second workings-out of each element's styles and of where its blocks are leave it
(styles_tool.py, blocks_tool.py). It gathers everything that lies in a block into one list, and answers each
question from the list. What lies on either side of a run of white space in its line settles whether it becomes a
space. A block's first things settle whether it begins with a drop cap. What was written before an id settles
where the id stands. The first thing written inside a link settles where the link begins.

The test makes the book: a document written to exercise every rule of importing, the document written for the
test of blocks, documents and sheets made at random, a document that goes wrong partway, one that is not XML at
all, one with nothing in it, a file the book lacks, and a picture that stands in the spine. Its package also lists
other pictures, of each kind and some twice, one that the book lacks, and a file that is not a picture, so that the
importer finds a document's pictures among them by their paths, or finds none. Its spine sets two documents aside,
so that a link to either is a note's reference.

usage: import_tool.py BN_BUNDLE BN_CSS WORK_DIR
"""

from __future__ import annotations

import html.entities
import random
import re
import shutil
import subprocess
import sys
import unicodedata
import xml.parsers.expat
from pathlib import Path
from urllib.parse import quote

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import blocks_tool  # noqa: E402
import jpeg_tool  # noqa: E402
import png_tool  # noqa: E402
import css_cascade_tool  # noqa: E402
import css_tool  # noqa: E402
import sheets_tool  # noqa: E402
import styles_tool  # noqa: E402
from blocks_tool import blockish, name_of  # noqa: E402
from css_tool import Failure, expect  # noqa: E402
from styles_tool import ALIGNS, BITS, MARKERS  # noqa: E402

BLANK = " \t\n\r\f"
FAMILIES = ("unset", "serif", "sans", "mono", "script", "other")
MOST_HELD = 64       # The most white space as written that the importer keeps from before a block's first text.
MOST_FIRST = 64      # The longest text that may stand for a picture that is a drop cap.
MOST_NAME = 255      # The longest id, and the longest text that stands for a picture.
MOST_LANGUAGE = 23   # The longest language tag that a segment keeps.
NO_PICTURE = 65535
PICTURE_TYPES = ("image/png", "image/jpeg", "image/gif", "image/svg+xml")
NO_SIZE = (0, 0, 0)
# Characters that stay inside a word between two of its characters, for `capitalize`: apostrophes, periods and
# middle dots. Between anything else, each ends the word.
JOINERS = set("'.\u00b7\u2018\u2019\u2024\u2027\uff07\uff0e")


def word_role(ch: str) -> str:
    """What a character is to a word, by its Unicode category: part of one (a letter, a digit or a spacing mark), a
    joiner, a separator (white space, punctuation, a symbol, and the zero width space, where a line may end), or
    nothing (a combining mark, and the soft hyphen and other characters that format text)."""
    category = unicodedata.category(ch)
    if ch in JOINERS:
        return "joiner"
    if ch == "\u200b":
        return "separator"
    if category in ("Mn", "Me", "Cf"):
        return "nothing"
    return "word" if category[0] in "LNM" else "separator"


def word_after(word: str, role: str) -> str:
    """Where text is with respect to words after a character: outside one, inside one, or after a word's character
    and a joiner."""
    return {"word": "inside", "separator": "outside", "nothing": word,
            "joiner": "joined" if word == "inside" else "outside"}[role]


def in_case(text: str, transform: str, word: str) -> tuple[str, str]:
    """Text in the case that `text-transform` asks for, by Python's own case mappings of each character alone, and
    where the text ends with respect to words. `capitalize` puts in titlecase each letter that begins a word and
    changes in uppercase."""
    out = []
    for ch in text:
        role = word_role(ch)
        if transform == "uppercase":
            out.append(ch.upper())
        elif transform == "lowercase":
            out.append(ch.lower())
        elif transform == "capitalize" and role == "word" and word == "outside" and ch.upper() != ch:
            out.append(ch.title())
        else:
            out.append(ch)
        word = word_after(word, role)
    # The importer composes the text after it cases it: a letter that becomes a letter and marks may compose again.
    return styles_tool.composed("".join(out)) if transform != "none" else text, word
PLAIN = (0, 0, 0, False, 0, 1000, 0)  # The style of a block's text before any style item.
MARKS = {0x22, 0x27, 0xA1, 0xAB, 0xBB, 0xBF, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2039, 0x203A}
# The blanks, and the signs that books set in rows as ornaments: the characters that have no letter spacing before a
# block's first other character, and what may stand among them with no width.
ORNAMENTS = {*range(0x21), *map(ord, "*+-=_~"), 0xA0, 0xAD, 0xB7, *range(0x2000, 0x2016), *range(0x2020, 0x2030),
             0x2042, 0x2043, *range(0x204E, 0x2054), *range(0x2055, 0x2070), *range(0x2190, 0x2C00), 0x3000,
             *range(0xFE00, 0xFE10), 0xFEFF}
REASONS = ("none", "no-file", "unreadable", "not-XML", "no-memory")


def is_letter(ch: str) -> bool:
    """Whether a character is a letter of the Latin, Greek or Cyrillic alphabets, as the importer counts them."""
    code = ord(ch)
    return ("A" <= ch <= "Z" or "a" <= ch <= "z" or (0xC0 <= code <= 0x24F and code not in (0xD7, 0xF7)) or
            (0x370 <= code <= 0x3FF and code not in (0x37E, 0x387)) or
            (0x400 <= code <= 0x52F and not 0x482 <= code <= 0x489) or 0x1E00 <= code <= 0x1FFF)


def printable(data: bytes) -> str:
    return "".join(f"\\x{byte:02X}" if byte < 0x20 or byte == 0x5C else chr(byte) for byte in data)


def cut(data: bytes, most: int) -> bytes:
    """Returns as much of some text as the importer keeps, ending at the end of a character."""
    if len(data) <= most:
        return data
    at = most
    while at > 0 and data[at] & 0xC0 == 0x80:
        at -= 1
    return data[:at]


def numbers(length: tuple) -> str:
    return ",".join(str(amount) for amount in length)


def attribute_length(value: str) -> tuple[int, int, int]:
    """Reads a picture's `width` or `height` as a length: a number of CSS pixels with or without `px` after it, or a
    percentage, either one whole or with a fraction; no size for anything else."""
    value = value.strip(" \t\n\r")
    at = whole = thousandths = 0
    digits = False
    while at < len(value) and "0" <= value[at] <= "9":
        whole = min(1_000_000, whole * 10 + int(value[at]))
        at += 1
        digits = True
    if at < len(value) and value[at] == ".":
        scale = 100
        at += 1
        while at < len(value) and "0" <= value[at] <= "9":
            thousandths += int(value[at]) * scale
            scale //= 10
            at += 1
            digits = True
    unit = value[at:]
    if not digits or unit not in ("", "%") and css_tool.lower(unit) != "px":
        return NO_SIZE
    parts = 64 if unit == "%" else 8
    amount = min(whole * parts + thousandths * parts // 1000, 32767)
    return (0, 0, amount) if unit == "%" else (0, amount, 0)


def picture_size(data: bytes | None, kind: str) -> tuple[int, int] | None:
    """Reads a picture's size in pixels in Python: a PNG's header and a JPEG's frame header with the second readings
    of the end-to-end tests (png_tool, jpeg_tool), a GIF's logical screen, and an SVG's `width` and `height` (the
    test's drawings give them as plain numbers). Returns None where there is no file, or no size can be read."""
    if data is None:
        return None
    if kind == "image/png":
        reading = png_tool.read_png(data, rows_wanted=False)
        return reading.header[:2] if reading.header and all(reading.header[:2]) else None
    if kind == "image/jpeg":
        # A header that can be read provides a size, whether or not the picture is one that Biblionaut draws.
        reading = jpeg_tool.read_jpeg(data, rows_wanted=False)
        return reading.header[:2] if reading.header and all(reading.header[:2]) else None
    if kind == "image/gif":
        if len(data) < 10 or data[:6] not in (b"GIF87a", b"GIF89a"):
            return None
        width, height = int.from_bytes(data[6:8], "little"), int.from_bytes(data[8:10], "little")
        return (width, height) if width and height else None
    if kind == "image/svg+xml":
        found = re.search(rb'<svg[^>]*\bwidth="(\d+)"[^>]*\bheight="(\d+)"', data)
        expect(found is not None, "a drawing that the test wrote does not state its size plainly")
        return int(found.group(1)), int(found.group(2))
    return None


def star(from_book: bool) -> str:
    return "*" if from_book else ""


class Chapter:
    """An imported document: the lines that `bn-bundle chapter` prints for it, and what `bn-bundle import` counts."""

    def __init__(self, sheets: list[bytes], document: bytes, known: list, language: bytes, path: bytes = b"",
                 pictures: dict[bytes, int] | None = None, sizes: dict[int, tuple[int, int]] | None = None,
                 chapters: dict[bytes, tuple[int, bool]] | None = None, closed_at: int | None = None) -> None:
        # `closed_at` is where the end tags begin that the test added to a document that goes wrong there.
        self.entities_left_out = 0
        # The document's path and folder, the book's pictures by their paths, and the book's chapters by their
        # paths, each chapter with whether the spine sets it aside.
        self.path = path
        self.base = sheets_tool.folder_of(path)
        self.pictures = pictures or {}
        self.pictures_written = self.pictures_unknown = self.pictures_alone = 0
        self.sizes = sizes or {}
        self.numbers: set[int] = set()  # The numbers of the book's pictures that the chapter shows.
        self.chapters = chapters or {}
        self.links = self.links_to_notes = self.links_outside = self.places_left_out = 0
        # The link that is open as one block ends and the next begins: a link whose element has opened and that has
        # not yet been written, as {"element": which, "to": what link_of() returned, "begun": False}; or None.
        self.link: dict | None = None

        def entity(name: str) -> str:
            # Returns the character for one of HTML's names, and nothing for any other name.
            code = 0x27 if name == "apos" else html.entities.name2codepoint.get(name)
            if code is None:
                self.entities_left_out += 1
                return ""
            return chr(code)

        # The importer writes the quotation marks that elements generate, in the marks of the text's language, or of
        # the book's: a tag too long to be a tag names no language.
        own = language.decode("utf-8") if len(language) <= MOST_LANGUAGE else ""
        self.blocks = blocks_tool.Blocks(sheets, document, known, entity, css_cascade_tool.bytes_as_text(own),
                                         closed_at)
        self.styles = self.blocks.styles
        self.own = css_tool.lower(css_cascade_tool.bytes_as_text(language.decode("utf-8")))
        self.held_left_out = self.ids_left_out = self.dropped = self.characters = 0
        # How many times a run of text had a style for which the book stated what the text is not.
        self.said_not = 0
        self.ornaments_unspaced = 0

        # Everything in the document, in its order, including what is not shown, for its ids and its tags.
        self.events: list[tuple] = []
        for element in self.styles.root:
            self.go(element, False)

        # Each block as a list of what lies in it; then what the importer writes of each block.
        self.made: list[dict] = []
        self.gather()
        # How many blocks head() has handled so far; for the last of them, if it was in a cell, its outermost cell's
        # table and row; and the blocks that began that row and that table.
        self.headed = 0
        self.in_cell: tuple | None = None
        self.row_first = self.table_first = self.first_row = 0
        # A floated block that holds nothing but a picture standing for a letter waits for the block after it. If
        # text begins that block, and it is a plain paragraph, the picture is its first character and its drop cap,
        # and the picture's block is not written. Otherwise the picture's block is written as it is. Either way,
        # the ids between the two blocks are at the start of whichever block is written next.
        blocks, self.made = self.made, []
        written = []
        self.pictures_carried = self.pictures_not_carried = 0
        self.pictures_on_lines = 0
        at = 0

        def put(block: dict) -> None:
            # A block of the document is one block of the chapter, or several where a picture is alone on a line
            # of it.
            parts, late_ids, late_links = self.pieces(block)
            self.pictures_on_lines += len(parts) - 1
            for piece in parts:
                self.made.append(piece)
                written.append(self.write(piece))
            if at < len(blocks):
                blocks[at]["ids"] = late_ids + blocks[at]["ids"]
                blocks[at]["things"] = late_links + blocks[at]["things"]
                blocks[at]["tags"] = [0] * len(late_links) + blocks[at]["tags"]
            else:
                self.after = late_ids + self.after
                self.trailing = late_links + self.trailing

        while at < len(blocks):
            block = blocks[at]
            after = blocks[at + 1] if at + 1 < len(blocks) else None
            at += 1
            if not self.may_be_dropped(block):
                put(block)
            elif after is not None and self.takes_picture(after):
                picture = next(thing for thing in block["things"] if thing[0] == "picture")
                inside = [thing[1] for thing in block["things"] if thing[0] == "id"]
                links = [thing for thing in block["things"] if thing[0] in ("a", "/a")]
                merged = dict(after, source=block["source"], ids=block["ids"] + inside + after["ids"],
                              things=links + after["things"], tags=[0] * len(links) + after["tags"],
                              carried=picture)
                self.pictures_carried += 1
                at += 1
                put(merged)
            else:
                self.pictures_not_carried += 1
                late = self.after if after is None else after["ids"]
                if after is None:
                    self.after = []
                else:
                    after["ids"] = []
                self.made.append(block)
                head, items, ids = self.write(block)
                written.append((head, items, ids + [(0, name) for name in late]))

        # The languages, in the order a style item first names each.
        named: list[int] = []
        for _, items, _ in written:
            for item in items:
                if item[0] == "style" and item[1][4] and item[1][4] not in named:
                    named.append(item[1][4])
        self.lines = [f"chapter whole 0 {len(document)}"]
        self.lines += ["language " + printable(self.styles.languages[number - 1].encode("latin-1")) for number in named]
        # The size of each of the book's pictures that the chapter shows and whose size can be read, in the order
        # of the pictures' numbers.
        self.lines += [f"size {number} {self.sizes[number][0]} {self.sizes[number][1]}" for number in sorted(self.numbers)
                       if number in self.sizes and max(self.sizes[number]) <= 65535]
        for block, (head, items, ids) in zip(self.made, written):
            self.lines += self.tell(block, head, items, ids, named)
        self.lines += ["id " + printable(name) for name in self.after]
        # The importer writes links opened after the last block nowhere, but still counts a place's name that is too
        # long to keep as left out.
        for event in self.trailing:
            self.follow_link(event)

        left = self.styles.left_out
        self.figures = {"blocks": len(self.made), "characters": self.characters, "dropped": self.dropped,
                        "entities_left_out": self.entities_left_out, "held_left_out": self.held_left_out,
                        "too_deep": left["styles_too_deep"], "languages": len(self.styles.languages),
                        "pictures": self.pictures_written, "pictures_unknown": self.pictures_unknown,
                        "pictures_alone": self.pictures_alone,
                        "pictures_sized": len([number for number in self.numbers if number in self.sizes]),
                        "links": self.links, "links_to_notes": self.links_to_notes,
                        "links_outside": self.links_outside,
                        "left_out": (self.entities_left_out + self.held_left_out + self.ids_left_out +
                                     self.places_left_out + left["styles_too_deep"] + left["languages_left_out"] +
                                     self.blocks.drawings_left_out)}

    def go(self, element, hidden: bool, drawing: bool = False) -> None:
        """Appends one element and everything inside it as events. The places are those that the second working-out
        of the blocks assigned, counted the same way. `drawing` is whether the element is inside a drawing, where
        the text, the line ends and the rules have no place."""
        events, blocks = self.events, self.blocks
        hidden = hidden or element.came["display"] == "none"
        events.append(("tag", element.at))
        at = None if hidden else blocks.opens_at[id(element)]
        if not hidden:
            if at in blocks.ends:
                events.append(("end",))
            if blockish(element):
                events.append(("bound",))
        attributes = element.attributes
        name = attributes["id"] if "id" in attributes else attributes.get("name", "") if name_of(element) == "a" else ""
        if name:
            events.append(("id", name.encode("utf-8")))
        # Every `a`, shown or not, and what it leads to if it is a link.
        link = name_of(element) == "a"
        if link:
            events.append(("a", id(element), self.link_of(attributes)))
        if hidden:
            for child in element.children:
                self.go(child, True)
            events.append(("tag", element.end_at))
            if link:
                events.append(("/a", id(element)))
            return

        at += 1
        if name_of(element) in ("br", "hr") and not drawing:
            if at in blocks.begins:
                events.append(("begin", blocks.begins[at]))
            if name_of(element) == "br":
                events.append(("br",))
            at += 1
        if name_of(element) == "wbr" and not drawing:
            events.append(("wbr", element))
        if blocks_tool.is_picture(element):
            if at in blocks.begins:
                events.append(("begin", blocks.begins[at]))
            events.append(("picture", cut(attributes.get("alt", "").encode("utf-8"), MOST_NAME), element,
                           self.picture_of(element)))
            at += 1
        inside_drawing = drawing or blocks_tool.is_drawing(element)
        for part in element.content:
            if isinstance(part, str):
                # The importer writes what an element generates after its content once it has reached the element's
                # end tag.
                if isinstance(part, styles_tool.Generated) and part.after:
                    events.append(("tag", element.end_at))
                if inside_drawing:
                    continue
                if at in blocks.begins:
                    events.append(("begin", blocks.begins[at]))
                events.append(("text", part, element))
                at += 1
            else:
                self.go(part, False, inside_drawing)
                if part.came["display"] != "none":
                    at = blocks.closes_at[id(part)] + 1
        if at < len(blocks.places) and blocks.places[at][0] == "empty" and blocks.places[at][1] is element:
            # An item with nothing in it: a block of one line end, which begins at the last tag before the item's
            # end tag. That is the item's own tag where the item is one empty-element tag (`<li/>`), whose end the
            # parser reports where the tag ends.
            events.append(("begin", blocks.begins[at]))
            events.append(("br",))
            at += 1
        expect(at == blocks.closes_at[id(element)], "the places that the two computations reach differ")
        events.append(("tag", element.end_at))
        if link:
            events.append(("/a", id(element)))
        if at in blocks.float_ends:
            events.append(("float ends",))
        if at in blocks.ends:
            events.append(("end",))
        if blockish(element):
            events.append(("bound",))

    def picture_of(self, element) -> tuple[int, tuple, tuple]:
        """Returns a picture's number among the book's pictures, found by the file its `src` or `href` names, and its
        width and height as the book's styles give them, or else as its attributes do."""
        attributes = element.attributes
        if name_of(element) == "img":
            source = attributes.get("src", "")
        else:
            source = attributes.get("href")
            if source is None:
                source = next((value for name, value in attributes.items() if name.rpartition(":")[2] == "href"), "")
        path = sheets_tool.resolved(self.base, source)
        number = self.pictures.get(path, NO_PICTURE) if path is not None else NO_PICTURE
        sizes = element.came["sizes"]
        width = sizes["width"] if "width" in sizes else attribute_length(attributes["width"]) \
            if "width" in attributes else NO_SIZE
        height = sizes["height"] if "height" in sizes else attribute_length(attributes["height"]) \
            if "height" in attributes else NO_SIZE
        return number, width, height

    def link_of(self, attributes: dict) -> tuple | None:
        """Returns what an `a` leads to, if it is a link: (whether it leads out of the book, the chapter, the place's
        name, whether it is a note's reference whatever its text, whether the name is too long to keep). Returns None
        if it is not a link."""
        href = attributes.get("href")
        if href is None:
            href = next((value for name, value in attributes.items() if name.rpartition(":")[2] == "href"), None)
        href = (href or "").strip(" \t\n\r")
        if not href:
            return None

        def words(value: str) -> list[str]:
            return re.split("[ \t\n\r]+", value)

        note = any(":" in name and name.rpartition(":")[2] == "type" and "noteref" in words(value)
                   for name, value in attributes.items()) or "doc-noteref" in words(attributes.get("role", ""))
        path = self.path if href[0] in "#?" else sheets_tool.resolved(self.base, href)
        if path is not None and path.startswith(b"/"):
            path = None  # A name in the ZIP file that no reference resolves to.
        chapter = self.chapters.get(path) if path else None
        if chapter is None:
            return (True, 0, b"", False, False)
        number, linear = chapter
        # The place: what follows the first '#', with each %XX of two hex digits decoded to the byte it stands for.
        raw = href.partition("#")[2].encode("utf-8")
        place = bytearray()
        at = 0
        while at < len(raw):
            pair = raw[at + 1:at + 3]
            if raw[at] == ord("%") and len(pair) == 2 and all(chr(ch) in "0123456789abcdefABCDEF" for ch in pair):
                place.append(int(pair, 16))
                at += 3
            else:
                place.append(raw[at])
                at += 1
        too_long = len(place) > MOST_NAME
        return (False, number, b"" if too_long else bytes(place), note or not linear, too_long)

    def follow_link(self, event: tuple) -> bool:
        """Updates the open link for an `a` that opens or closes: an `a` that is a link opens a link if none is open,
        and the close of the open link's own element ends it. Returns True if it ended a link that was written."""
        if event[0] == "a":
            if self.link is None and event[2] is not None:
                self.link = {"element": event[1], "to": event[2], "begun": False}
                self.places_left_out += 1 if event[2][4] else 0
            return False
        if self.link is not None and self.link["element"] == event[1]:
            begun = self.link["begun"]
            self.link = None
            return begun
        return False

    def link_item(self, raised: bool) -> tuple:
        """Begins the open link before text that is raised or not, and returns the item that begins it."""
        outside, chapter, place, note, _ = self.link["to"]
        kind = "outside" if outside else "note" if note or raised else "inside"
        self.link["begun"] = True
        self.links += 1
        self.links_to_notes += 1 if kind == "note" else 0
        self.links_outside += 1 if outside else 0
        return ("link", kind, chapter, place)

    def gather(self) -> None:
        """Puts what lies in each block into the block's list: its characters, each with whether white space is kept
        as written where it stands and the element whose text it is; its line ends, those of `br` and those that
        `pre-line` keeps; its pictures and ids; and the end of the floated text that the block began with."""
        block = None
        tag = 0
        before: list[str] = []   # White space as written since the last block or boundary.
        word = "outside"         # Where the text is with respect to words, for `capitalize`.
        waiting: list[bytes] = []  # Ids met between blocks: they are at the start of the next.
        links: list[tuple] = []  # `a`s opened and closed between blocks: the first things of the next.
        for number, event in enumerate(self.events):
            what = event[0]
            if what == "tag":
                tag = event[1]
            elif what == "bound":
                before = []
                word = "outside"
            elif what == "end":
                block = None
                before = []
            elif what == "begin":
                # What began the block is the event after this one.
                by_text = number + 1 < len(self.events) and self.events[number + 1][0] == "text"
                block = {"fact": self.blocks.facts[event[1]], "source": tag, "before": before, "ids": waiting,
                         "things": links, "tags": [tag] * len(links), "by_text": by_text}
                self.made.append(block)
                before, waiting, links = [], [], []
            elif what in ("a", "/a"):
                (links if block is None else block["things"]).append(event)
                if block is not None:
                    block["tags"].append(tag)
            elif what == "id":
                if len(event[1]) > MOST_NAME:
                    self.ids_left_out += 1
                elif block is None:
                    waiting.append(event[1])
                else:
                    block["things"].append(event)
                    block["tags"].append(tag)
            elif block is not None and block["fact"]["kind"] == "rule":
                continue  # A rule has nothing in it.
            elif what == "text":
                _, text, element = event
                text, word = in_case(text, element.came["text"].transform, word)
                white_space = element.came["lines"].white_space
                as_written = white_space == "as written"
                if block is not None:
                    block["things"] += [("line end",) if ch == "\n" and white_space == "line ends" else
                                        ("character", ch, as_written, element) for ch in text]
                    block["tags"] += [tag] * len(text)
                elif as_written:
                    before += list(text)
            elif block is not None:
                block["things"].append(event)
                block["tags"].append(tag)
            if what == "br":
                word = "outside"  # A word ends with its line.
        self.after = waiting
        self.trailing = links

    def pieces(self, block: dict) -> tuple[list[dict], list[bytes], list[tuple]]:
        """Returns the blocks that the importer writes for a block of the document, with the ids and the links of a
        last part that it does not write. A picture that is alone on a line of a paragraph or a heading, in no cell,
        is a block of its own: one with the block's start or a line end before it, and a line end or the block's end
        after it. The line end after it is not written. What comes before it is one block, which ends with its line
        end, and what comes after it is another, which is written if it has anything in it."""
        fact = block["fact"]
        things, tags = block["things"], block["tags"]
        if fact["kind"] not in ("paragraph", "heading") or fact["cell"] is not None:
            return [block], [], []
        made: list[dict] = []
        link = None if self.link is None else dict(self.link)
        start = 0
        source = block["source"]
        wrote = after_end = False  # Something is written of this part; and the last of it is a line end.
        blanks: list[str] = []     # White space as written before this part's first text.

        def part(some: list[tuple], some_tags: list[int], began: int) -> dict:
            first = not made
            piece = dict(block, things=some, tags=some_tags, source=began, rest=not first)
            if not first:
                piece.update(ids=[], before=[])
                piece.pop("carried", None)
            return piece

        at = 0
        while at < len(things):
            thing = things[at]
            what = thing[0]
            if what == "a":
                if link is None and thing[2] is not None:
                    link = {"element": thing[1], "begun": False}
            elif what == "/a":
                if link is not None and link["element"] == thing[1]:
                    link = None
            elif what in ("id", "float ends") or (what == "line end" and not wrote):
                pass  # A line end that `pre-line` keeps is dropped before a block's first text.
            elif what in ("br", "line end"):
                wrote = after_end = True
            elif what == "character" and thing[1] in BLANK and not thing[2]:
                pass  # White space that collapses.
            elif what == "character" and thing[1] in BLANK and not wrote:
                blanks.append(thing[1])  # White space as written, which the importer holds.
            elif what == "character":
                wrote, after_end = True, False
                if link is not None:
                    link["begun"] = True
            else:
                # A picture. The importer holds it if it is the first thing of a part that waits to learn whether it
                # holds nothing else, or if it begins a later line and no link is open.
                whole = not made
                waits = "carried" not in block and (fact["holder"] is None and fact["letter"] is None) if whole \
                    else True
                kept = self.held((block["before"] if whole else []) + blanks)[0]
                begins_part = not wrote and waits and not kept
                begins_line = wrote and after_end and link is None
                alone = False
                end = at + 1
                ahead = None if link is None else dict(link)
                if begins_part or begins_line:
                    held_link = begins_part and ahead is not None and not ahead["begun"]
                    if held_link:
                        ahead["begun"] = True
                    alone = True
                    while end < len(things):
                        next_thing = things[end]
                        if next_thing[0] == "a":
                            if ahead is None and next_thing[2] is not None:
                                if held_link:
                                    alone = False  # A second link settles the block that holds the first.
                                    break
                                ahead = {"element": next_thing[1], "begun": False}
                        elif next_thing[0] == "/a":
                            if ahead is not None and ahead["element"] == next_thing[1]:
                                ahead = None
                        elif next_thing[0] in ("br", "line end"):
                            break
                        elif next_thing[0] not in ("id", "float ends") and \
                                not (next_thing[0] == "character" and next_thing[1] in BLANK and not next_thing[2]):
                            alone = False
                            break
                        end += 1
                if alone:
                    if begins_line:
                        # The block before it, which has the ids that stand between the picture and the line's end:
                        # the importer has not ended that block when it meets them.
                        late = [index for index in range(at + 1, end) if things[index][0] == "id"]
                        made.append(part(things[start:at] + [things[index] for index in late],
                                         tags[start:at] + [tags[index] for index in late], source))
                        rest = [index for index in range(at, end) if index not in late]
                        made.append(part([things[index] for index in rest], [tags[index] for index in rest],
                                         tags[at]))
                    else:
                        made.append(part(things[start:end], tags[start:end], source))
                    # A link ends with the block it began in.
                    link = None if ahead is None or ahead["begun"] else ahead
                    if end < len(things):
                        source = tags[end]
                    start = at = end + 1
                    wrote = after_end = False
                    blanks = []
                    continue
                wrote, after_end = True, False
                if link is not None:
                    link["begun"] = True
            at += 1
        last = things[start:]
        solid = any(thing[0] in ("picture", "br") or (thing[0] == "character" and thing[1] not in BLANK)
                    for thing in last)
        if not made or solid:
            made.append(part(last, tags[start:], source))
            return made, [], []
        # Nothing follows the last picture: the ids there are at the start of the next block that is written, and
        # a link that opens there is still open in that block.
        return made, [thing[1] for thing in last if thing[0] == "id"], \
            [thing for thing in last if thing[0] in ("a", "/a")]


    def may_be_dropped(self, block: dict) -> bool:
        """Whether a block holds nothing but a picture that may be the drop cap of the paragraph after it: a paragraph
        inside a floated block element, in no cell, with no drop cap of its own, whose only content is one picture
        that no link is open around, and whose `alt` is one letter with at most two quotation marks before it."""
        fact = block["fact"]
        if fact["kind"] != "paragraph" or not fact["floated"] or fact["cell"] is not None or \
                fact["holder"] is not None or fact["letter"] is not None:
            return False
        open_links: list[int] = []
        pictures = []
        as_written = list(block["before"])  # White space as written before the picture, which the importer holds.
        for thing in block["things"]:
            if thing[0] == "a" and thing[2] is not None:
                open_links.append(thing[1])
            elif thing[0] == "/a" and thing[1] in open_links:
                open_links.remove(thing[1])
            elif thing[0] == "picture":
                if open_links or pictures or self.held(as_written)[0]:
                    return False
                pictures.append(thing)
            elif thing[0] in ("br", "line end") or (thing[0] == "character" and thing[1] not in BLANK):
                return False
            elif thing[0] == "character" and thing[2]:
                if pictures:
                    return False  # White space as written after the picture is text.
                as_written.append(thing[1])
        if len(pictures) != 1:
            return False
        alt = pictures[0][1].decode("utf-8", "replace")
        marks = 0
        while alt and ord(alt[0]) in MARKS and marks < 2:
            alt = alt[1:]
            marks += 1
        return len(alt) == 1 and is_letter(alt)

    @staticmethod
    def takes_picture(block: dict) -> bool:
        """Whether a block takes the floated picture before it as its drop cap: a paragraph that text begins, that
        is not floated, is in no cell, and has no drop cap of its own."""
        fact = block["fact"]
        return block["by_text"] and fact["kind"] == "paragraph" and not fact["floated"] and \
            fact["cell"] is None and fact["holder"] is None and fact["letter"] is None

    def run_of(self, text, size: int) -> tuple:
        """Returns the style of text as a style item records it: its size relative to its block's size, and its
        language as none if it is the book's own."""
        language = text.language
        if language and css_tool.lower(self.styles.languages[language - 1]) == self.own:
            language = 0
        # A bit counts as the book's only where it is set: nothing records what the book stated the text is not.
        self.said_not += 1 if set(text.from_book) - set(text.bits) else 0
        return (sum(1 << BITS.index(bit) for bit in text.bits),
                sum(1 << BITS.index(bit) for bit in text.from_book if bit in text.bits),
                FAMILIES.index(text.family), text.family_from_book, language,
                min(65535, (text.size * 1000 + size // 2) // size) if size else 1000, text.letter_spacing)

    @staticmethod
    def held(blanks: list[str]) -> tuple[list[str], int]:
        """Returns what the importer keeps of the white space as written before a block's first text: what follows the
        last line end, up to MOST_HELD characters of it; and how much more there was."""
        if "\n" in blanks:
            blanks = blanks[len(blanks) - blanks[::-1].index("\n"):]
        return blanks[:MOST_HELD], max(0, len(blanks) - MOST_HELD)

    def write(self, block: dict) -> tuple[str, list[tuple], list[tuple]]:
        """Returns what the importer writes of a block: the line it begins with, its items, and its ids, each with how
        many characters into the block it is."""
        fact = block["fact"]
        container = fact["container"]
        size = container.came["text"].size if container is not None else 1000
        things = block["things"]

        # Its lines: what lies between the line ends.
        solid = [at for at, thing in enumerate(things)
                 if thing[0] in ("picture", "br") or (thing[0] == "character" and thing[1] not in BLANK)]
        first = solid[0] if solid else len(things)
        kept, over = self.held(block["before"] + [thing[1] for thing in things[:first]
                                                  if thing[0] == "character" and thing[2]])

        # What the importer writes, in order: ("text", its style, its bytes, whether a link may begin with it),
        # ("picture", the text that stands for it), ("id", its name), ("float ends",), and each `a` opened and
        # closed. Collapsed white space becomes a space where something is written before it in its line and
        # something after it, and the importer writes the space when it writes what comes after. Neither such a
        # space, nor held white space, nor a line end begins a link.
        out: list[tuple] = []
        space = None
        begun = False  # Something has been written in this line.
        for at, thing in enumerate(things):
            what = thing[0]
            if what in ("id", "float ends", "a", "/a"):
                out.append(thing)
                continue
            if what == "line end" and at < first:
                continue  # A line end that `pre-line` keeps is dropped before the block's first text.
            if what in ("br", "line end"):
                out.append(("text", None, b"\n", False))
                space, begun, kept, over = None, False, [], 0
                continue
            if at < first:
                # White space before the block's first text: held() has worked out what is kept of it. A `wbr` there
                # is nothing, as nothing has been written of the block.
                continue
            if what == "character" and thing[1] in BLANK and not thing[2]:
                if begun and space is None:
                    space = self.run_of(thing[3].came["text"], size)
                continue
            run = self.run_of(thing[1 if what == "wbr" else 2 if what == "picture" else 3].came["text"], size)
            if space is not None:
                out.append(("text", space, b" ", False))
                space = None
            # The importer writes the held white space with the first thing it writes, and then counts what there
            # was no room to hold as left out.
            out += [("text", run, blank.encode(), False) for blank in kept]
            self.held_left_out += over
            kept, over = [], 0
            # A `wbr` is a zero width space, where the setter may end a line.
            out.append(("picture", thing[1], thing[3]) if what == "picture" else
                       ("text", run, "\u200b".encode("utf-8"), True) if what == "wbr" else
                       ("text", run, thing[1].encode("utf-8"), True))
            begun = True
        # Each thing before a first letter has the style that its rule assigns. This first style decides whether a
        # link is a note's reference, whatever the second style is.
        first_runs = [thing[1] if thing[0] == "text" else None for thing in out]

        # A drop cap: the first things written decide whether the block's first characters are one.
        settled, dropped = 0, 0
        alone = False
        written = [at for at, thing in enumerate(out) if thing[0] != "id"]
        marks: list[int] = []
        # A link may begin with what a block holds back while the importer waits to learn what the block's first
        # things are. Once such a link has ended, the importer holds nothing more, and another link that opens
        # then settles the block before it begins.
        link = None if self.link is None else dict(self.link)
        held_link = held_link_ended = False
        rest = block.get("rest", False)
        if fact["kind"] != "rule" and not rest and (fact["holder"] is not None or fact["letter"] is not None):
            floated = fact["holder"] is not None
            settled = len(out)
            picture = letter = False
            for at in written:
                thing = out[at]
                if thing[0] == "a":
                    if link is None and thing[2] is not None:
                        if held_link:
                            settled = at
                            break
                        link = {"element": thing[1], "begun": False}
                    continue
                if thing[0] == "/a":
                    if link is not None and link["element"] == thing[1]:
                        held_link_ended = held_link_ended or link["begun"]
                        link = None
                    continue
                if thing[0] == "float ends":
                    if floated:
                        dropped = 1 if picture else len(marks) if letter else 0
                        settled = at
                        break
                    continue
                fits = False
                if thing[0] == "text" and thing[1] is not None and not picture and not letter and \
                        not held_link_ended:
                    ch = thing[2].decode("utf-8")
                    is_one = is_letter(ch) or (not floated and "0" <= ch <= "9")
                    if (is_one or (ord(ch) in MARKS and len(marks) < 2)) and \
                            (not marks or out[marks[0]][1] == thing[1]):
                        fits = True
                        marks.append(at)
                        letter = is_one
                elif thing[0] == "picture" and floated and not marks and not picture and len(thing[1]) <= MOST_FIRST:
                    fits = picture = True
                if not fits:
                    settled = at
                    break
                if link is not None and not link["begun"]:
                    link["begun"] = held_link = True
                if letter and not floated:
                    # The first letter, with the marks before it, in the style that its rule assigns.
                    own, rule_floats = fact["letter"]
                    run = self.run_of(own, size)
                    for mark in marks:
                        out[mark] = ("text", run, out[mark][2], out[mark][3])
                    dropped = len(marks) if rule_floats else 0
                    settled = at + 1
                    break
        elif fact["kind"] in ("paragraph", "heading") and "carried" not in block:
            # A paragraph or a heading that begins with a picture waits for what comes after the picture, and is a
            # picture that stands alone if nothing does; until then, an id goes at the block's start.
            things_written = [at for at in written if out[at][0] not in ("float ends", "a", "/a")]
            if things_written and out[things_written[0]][0] == "picture":
                settled = things_written[1] if len(things_written) > 1 else len(out)
                alone = len(things_written) == 1
                for at in written:
                    if at >= settled:
                        break
                    thing = out[at]
                    if thing[0] == "picture" and link is not None and not link["begun"]:
                        link["begun"] = held_link = True
                    elif thing[0] == "/a" and link is not None and link["element"] == thing[1]:
                        link = None
                    elif thing[0] == "a" and link is None and thing[2] is not None:
                        if held_link:
                            settled, alone = at, False
                            break
                        link = {"element": thing[1], "begun": False}
        # The floated picture that stood before the block is its first character, and its drop cap.
        carried = block.get("carried")
        if carried is not None:
            dropped = 1
        self.dropped += 1 if dropped else 0

        # The items, and where each id stands: at the block's start until the block's first characters are
        # settled. A link begins before the first text or picture in it that may begin a link, before that text's
        # style item, and ends where its element ends, or with the block if the block ends first.
        items: list[tuple] = []
        ids: list[tuple] = [(0, name) for name in block["ids"]]
        into = 0
        run = PLAIN
        words = False  # Whether the block has a character that is neither a blank nor an ornament yet.
        if carried is not None:
            items.append(("picture", carried[1], carried[3], 1))
            into = 1
            self.pictures_written += 1
            self.pictures_unknown += 1 if carried[3][0] == NO_PICTURE else 0
            if carried[3][0] != NO_PICTURE:
                self.numbers.add(carried[3][0])
        for at, thing in enumerate(out):
            if thing[0] in ("a", "/a"):
                if self.follow_link(thing):
                    items.append(("endlink",))
                continue
            if self.link is not None and not self.link["begun"] and \
                    (thing[0] == "picture" or (thing[0] == "text" and thing[3])):
                items.append(self.link_item(thing[0] == "text" and first_runs[at][0] & 32 != 0))
            if thing[0] == "id":
                ids.append((into if at >= settled else 0, thing[1]))
            elif thing[0] == "picture":
                items.append(("picture", thing[1], thing[2], 0 if alone else 1))
                into += 1
                self.pictures_written += 1
                self.pictures_unknown += 1 if thing[2][0] == NO_PICTURE else 0
                if thing[2][0] != NO_PICTURE:
                    self.numbers.add(thing[2][0])
            elif thing[0] == "text":
                own = thing[1]
                if own is not None and not words:
                    words = ord(thing[2].decode("utf-8")) not in ORNAMENTS
                    if not words and own[6] != 0:
                        own = (*own[:6], 0)
                        self.ornaments_unspaced += 1
                if own is not None and own != run:
                    run = own
                    items.append(("style", run))
                if items and items[-1][0] == "text":
                    items[-1] = ("text", items[-1][1] + thing[2])
                else:
                    items.append(("text", thing[2]))
                into += len(thing[2])
        if self.link is not None and self.link["begun"]:
            items.append(("endlink",))
            self.link = None
        self.characters += into or 1
        self.pictures_alone += 1 if alone else 0
        return self.head(block, dropped, alone), items, ids

    def head(self, block: dict, dropped: int, alone: bool = False) -> str:
        """The line a block begins with: its kind, a heading's level, where it began, and its style's fields. A block
        that is not the first of its element (`rest`) has none of what only the first has: the space before it, the
        page break before it, its marker and its indent."""
        fact = block["fact"]
        container = fact["container"]
        rest = block.get("rest", False)
        fields = []
        breaking = (1 if fact["breaks"] else 0) | (16 if fact["floated"] else 0) | (32 if fact["note"] else 0) | \
            (64 if fact["centred"] else 0) | (min(dropped, 3) << 8)
        own = keep_from_book = False
        if container is not None:
            came = container.came
            lines, size = came["lines"], came["text"]
            if lines.align != "unset" or lines.align_from_book:
                align = ALIGNS.index(lines.align) if lines.align != "unset" else 4
                fields.append(f"align={align}{star(lines.align_from_book)}")
            if lines.right_to_left:
                fields.append("direction=1")
            if size.size != 1000 or size.size_from_book:
                fields.append(f"size={size.size}{star(size.size_from_book)}")
            if lines.line_height is not None:
                how, much = lines.line_height
                fields.append("line=" + (f"{much},0,0,0" if how == "x" else "0," + numbers(much)) +
                              star(lines.line_height_from_book))
            elif lines.line_height_from_book:
                fields.append("line=0,0,0,0*")
            if lines.indent is not None and not rest:
                fields.append(f"indent={numbers(lines.indent)}{star(lines.indent_from_book)}")
            breaking |= (2 if came["keep"] else 0) | (4 if came["keep_together"] else 0) | \
                (8 if lines.spaces_as_written else 0)
            keep_from_book = came["keep_from_book"]
            # The bits count as the book's unless one of them comes from the element itself.
            own = (came["keep"] and not keep_from_book) or lines.spaces_as_written
            if fact["kind"] == "rule":
                # A rule that the book shows as a line; a line for which the book set no border is the `hr`'s own.
                (top, top_book), (bottom, bottom_book) = came["borders"]["top"], came["borders"]["bottom"]
                breaking |= 1024 if top or bottom else 0
                own = own or ((top or bottom) and not (top_book or bottom_book))
        if rest:
            fields.append("indent=0,0,0")
        for side in ("left", "right"):
            total, from_book = fact["sides"][side]
            if any(total) or from_book:
                fields.append(f"{side}={numbers(total)}{star(from_book)}")
        space = fact["space"]
        if (any(space.total) or space.from_book) and not rest:
            fields.append(f"before={numbers(space.total)}{star(space.from_book)}")
        if rest:
            fields.append(f"breaking={breaking & ~(1 | (3 << 8))}")
        elif breaking or keep_from_book:
            fields.append(f"breaking={breaking}{star(not own)}")
        if fact["quotes"] or fact["lists"]:
            fields.append(f"depths={fact['quotes']},{fact['lists']}")
        if fact["item"] is not None and not rest:
            lines = fact["item"].came["lines"]
            outer = "".join(f",{MARKERS.index(marker)},{number & 0xFFFFFFFF},{numbers(offset)}"
                            for marker, number, offset in fact["outer_markers"])
            fields.append(f"marker={MARKERS.index(lines.marker)},{fact['number'] & 0xFFFFFFFF}{outer}"
                          f"{star(lines.marker_from_book)}")
        if fact["cell"] is not None:
            table, row, column, rows, columns, header, depth = fact["cell"]
            fields.append(f"table={table},{row},{column},{rows},{columns},{1 if header else 0},{depth}")
        if fact["centred"]:
            fields.append(f"width={numbers(container.came['sizes']['width'])}*")
        # How far back its row and its table begin. A block in a cell begins a table where the block before it is in
        # no cell or in another outermost table. It begins a row there too, or where its outermost cell is in another
        # row.
        number = self.headed
        self.headed += 1
        if fact["cell"] is not None:
            same_table = self.in_cell is not None and self.in_cell[0] == fact["outer"][0]
            if not same_table:
                self.table_first, self.first_row = number, 0
            if not same_table or self.in_cell[1] != fact["outer"][1]:
                self.row_first = number
            # After the table's first row: how far that row's cells of the outermost table reach.
            if self.row_first == self.table_first and fact["cell"][6] == 1:
                self.first_row = max(self.first_row, fact["cell"][2] + fact["cell"][4])
            columns = 0 if self.row_first == self.table_first else min(self.first_row, 255)
            fields.append(f"starts={min(number - self.row_first, 65535)},{min(number - self.table_first, 65535)},"
                          f"{columns}")
        self.in_cell = fact["outer"] if fact["cell"] is not None else None
        kind, level = ("picture", 0) if alone else (fact["kind"], fact["level"])
        return " ".join([f"block {kind} {level} {block['source']}"] + fields)

    def tell(self, block: dict, head: str, items: list[tuple], ids: list[tuple], named: list[int]) -> list[str]:
        """Returns a block as `bn-bundle chapter` prints it, with each id before whatever stands at the same place."""
        out: list[str] = []
        next_id = 0

        def tell_ids(as_far_as: int) -> None:
            nonlocal next_id
            while next_id < len(ids) and ids[next_id][0] <= as_far_as:
                out.append("id " + printable(ids[next_id][1]))
                next_id += 1

        tell_ids(0)
        out.append(head)
        into = 0
        for item in items:
            tell_ids(into)
            if item[0] == "text":
                text = item[1]
                while text:
                    piece = len(text)
                    if next_id < len(ids) and ids[next_id][0] - into < piece:
                        piece = ids[next_id][0] - into
                    out.append("text " + printable(text[:piece]))
                    text = text[piece:]
                    into += piece
                    tell_ids(into)
            elif item[0] == "style":
                bits, from_book, family, family_from_book, language, size, spacing = item[1]
                number = named.index(language) + 1 if language else 0
                out.append(f"style {bits} {from_book} {family}{star(family_from_book)} {number} {size} {spacing}")
            elif item[0] == "link":
                _, kind, chapter, place = item
                out.append(f"link {kind} {chapter}" + (" " + printable(place) if place else ""))
            elif item[0] == "endlink":
                out.append("endlink")
            else:
                _, alt, (number, width, height), bits = item
                out.append(f"picture {number} {bits} {' '.join(str(part) for part in width + height)}" +
                           (" " + printable(alt) if alt else ""))
                into += 1
        tell_ids(1 << 32)
        out.append("end")
        return out


# ---- What the test makes.

SHEET = b"""p { margin: 0; text-indent: 1em } .first::first-letter { float: left; font-size: 3em; font-weight: bold }
.raised::first-letter { font-size: 2em; font-style: italic } .drop { float: left; font-size: 3em }
.gone { display: none } .inl { display: inline } .sc { font-variant: small-caps } .big { font-size: 1.5em }
code { font-family: monospace } h2 { font-size: 2em } .u { text-decoration: underline }
.not { font-weight: normal; font-style: normal; font-variant: normal } .level { vertical-align: baseline }
.sized { width: 20px; height: 50% } .half { height: 3em } .up { vertical-align: super }
.plainq::before, .plainq::after { content: "" } .noq { quotes: none } .yesq { quotes: auto }
.opens::before { content: open-quote } .closes::after { content: close-quote } .deeper::before { content: no-open-quote }
.pw { white-space: pre-wrap } .pl { white-space: pre-line } .nw { white-space: nowrap } .norm { white-space: normal }
.bs { white-space: break-spaces } .inh { white-space: inherit } address { white-space: pre-line }
.spaced { margin-top: 2em; text-indent: 3em; page-break-before: always }
.tu { text-transform: uppercase } .tl { text-transform: lowercase } .tc { text-transform: capitalize }
.tn { text-transform: none }
.ls { letter-spacing: 0.12em } .lsb { letter-spacing: 2px; font-size: 1.5em } .lsn { letter-spacing: normal }
.lst { letter-spacing: -0.05em }
"""

LONG_ID = "i" * 255
TOO_LONG_ID = "j" * 256
LONG_ALT = "ab" + ("é" * 127)   # 256 bytes: cut to 254, where a character ends.

DOCUMENT = (
    """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="EN-gb"><head><title id="title">A title</title>
<link rel="stylesheet" type="text/css" href="import.css"/></head><body id="body">
<h2 id="one">White   space</h2>
<p id="p1">  Runs  of \t white
   space   are <b>  one </b> space,<i> </i>set as <u>the first </u> <b>of them</b> is.  </p>
<p>None<span> </span>at a line's end <br/>  or its start, <b> </b> nor at the block's <i>end </i> </p>
<p><br/>After an empty line.<br/><br/>Two line ends.<br/></p><div><br/></div><div> <br/> </div>
<p>A soft hy&#173;phen stays, a no-break&#160;space and&nbsp;a named one are not white space,
and&#32;a numbered space is, a&#13;return &#13;&#13; and&#9;a tab.</p><p>&nbsp;</p><p>&#160; &#160;</p>
<h2>Names</h2>
<p>caf&eacute; &mdash; &ldquo;quoted&rdquo; &hellip; &amp; &lt;tag&gt; &nosuchname; &Eacute;&eacute;</p>
<p>&nosuchname;</p><div>&nbsp;<p>&copy; 1900</p>&euro;</div>
<p>Composed: cafe\u0301, a&#x301;, e&#x302;&#x323;, A&#x30a;&#x301;, q\u0301; not across a tag: o<i>&#x308;</i>;
one already: \u2329x\u232a \u1f77 \u00ea&#x323;; marks out of order, \u064a\u0651\u064b.</p>
<h2>Case</h2>
<p class="tu">stra\u00dfe <span class="tn">as written</span> \u01c6 \u0390</p><p class="tl">\u0391\u03a3 HELLO \u0130</p>
<p class="tc">don't jean-paul 3rd (hello) l\u00b7l\u00ed <i>wor</i>ld two<br/>lines <span class="gone">hidden </span>x<span
class="tn"> no</span>t, mid<span class="tu">dle</span></p><p class="first tc">first letter</p>
<h2 class="ls">Spaced <span class="lsb">more</span> <span class="lsn">not <i class="lst">less</i></span></h2>
<p class="lst">closer together<span class="lst"> and the same</span></p>
<p class="ls">*\u00a0 * <i>*</i><br/>\u2022 <span class="lsb">\u2014\u00b7</span></p><h3 class="ls">\u2766 II \u2766</h3>
<p class="ls"><a href="#one">* note</a> * two</p><p class="ls">\u201c* quoted</p><p class="lsb">\u00a7 * (3)</p>
<pre class="ls">  **  *
 - x - y</pre><p class="ls">#1 *</p><h3 class="ls">.x</h3><p class="ls"><img alt="first"/> * <b>\u2014\u5b57 *</b></p><p>plain <span class="ls">* * *</span></p>
<p class="ls">one<br/><img alt="alone"/><br/>* after it</p><p class="first ls">* not a letter</p>
<p class="first ls">A* b</p><p class="first ls">\u201c* c</p>
<h2>As written</h2>
<pre>
  first line, indented
    second\tline

  after an empty one
</pre>
<pre>one line</pre><pre>  </pre><pre>

</pre><pre>   <b>bold after held white space</b>  <i>and</i>
</pre><div><pre class="inl">  inline, as written  </pre> then  combined  <pre class="inl">  and  again</pre></div>
<p>Before <pre class="inl">   x   </pre>   after, <pre class="inl">y</pre>   <pre class="inl">  z</pre></p>
<pre>"""
    + " " * 70
    + """more white space than is held</pre><pre><br/>  after a line end</pre><pre>  <img src="a.png" alt="p"/>  </pre>
<pre>a<span id="in-pre">  </span>b</pre>
<h2>As CSS says</h2>
<p class="pw">  kept  as
written  </p><p class="bs">break  spaces</p><pre class="norm">  collapsed
  again  </pre><pre class="nw">no  wrap
here</pre>
<address>
  Line ends  kept,
  spaces  collapsed.

  After an empty line.
</address>
<p class="pl"><br/>
After a br, <span class="pw">  kept  </span> and <i class="norm">a
b</i> <b class="inh">c
d</b> then
 <span class="norm">collapsed
</span>
</p><div class="pl"><p>
inside
</p> between
<p class="norm">a
b</p></div>
<h2>Ids</h2>
<p id="p2">An id <a id="a1"/>in a line, <span id="s1">on a span</span>, <a name="named">by a name</a>, <A name="capital">in capitals</A>,
<a id="both" name="not-this">both</a>, <a id="">none</a>, at the end<a id="at-end"/></p>
<a id="between"/><p class="gone" id="hidden">Not shown <span id="in-hidden">at all</span></p>
<p>After white space <b id="after-space">here</b> and <span id="x1"/><span id="x2"/>two together.</p>
<p id=\""""
    + LONG_ID
    + """\">A long id.</p><p id=\""""
    + TOO_LONG_ID
    + """\">One too long.</p>
<h2>Pictures</h2>
<p>A picture <img src="a.png" alt="a small picture"/> in a line, <img src="b.png"/> one with nothing said,
<img src="c.png" alt=""/> and <img class="gone" src="d.png" alt="hidden"/> one hidden.</p>
<div><img src="e.png" alt=\""""
    + LONG_ALT
    + """\"/></div><div> <img src="f.png" alt="alone, with white space round it"/> </div>
<p>Text <img src="g.png" alt="g"/> <img src="h.png" alt="h"/> text.</p>
<h2>Which pictures</h2>
<p>By paths: <img src="../pictures/in-spine.png"/> <img src="/pictures/b.jpg"/> <img src="pics%20x/c.svg"/>
<img src="../d.gif#part"/> <img src="a.png?x=1"/> <img src="./../text/a.png"/> <img src="../../../d.gif"/></p>
<p>None: <img src="e.webp"/> <img src="missing.png"/> <img src="absent.png"/> <img src="https://example.com/a.png"/>
<img src="data:image/png;base64,AAAA"/> <img src=""/> <img/> <img src="#only-a-part"/> <img src="//host/a.png"/></p>
<p>Sizes: <img src="a.png" width="300" height="200.5"/> <img src="a.png" width="50%" height=" 12px "/>
<img src="a.png" width="auto" height="1e3"/> <img src="a.png" width="12PX" height=".25"/> <img src="a.png" width="x"/>
<img src="a.png" width="99999999" height="2.0625%"/> <img class="sized" src="a.png" width="1" height="2"/>
<img src="a.png" style="width: 10em" height="40"/> <img class="half" src="a.png" width="7"/></p>
<p>Of SVG: <svg xmlns:xlink="http://www.w3.org/1999/xlink" width="100%"><image xlink:href="../pictures/in-spine.png"
width="600" height="800"/></svg> <svg><image href="a.png" xlink:href="b.png"/><image xlink:href="../d.gif"
href="pics%20x/c.svg"/></svg> <svg:image svg:href="c.png"/>
<IMAGE href="a.png"/> <svg><image/><image xlink:href="a.png" svg:href="d.gif"/></svg>
<h:img src="a.png"/></p>
<div><img src="a.png" alt="alone"/></div><div> <a id="before-alone"/> <img src="pics%20x/c.svg" alt="also"/>
<a id="after-alone"/> </div>
<figure><img src="/pictures/b.jpg" alt="figure"/><figcaption>A caption.</figcaption></figure>
<div><svg><image xlink:href="../d.gif"/></svg></div><pre><img src="a.png" alt="in pre"/></pre>
<h3><img src="a.png" alt="a heading"/></h3><ul><li><img src="a.png" alt="an item"/></li></ul>
<table><tr><td><img src="a.png" alt="a cell"/></td></tr></table>
<p><img src="a.png" alt="first"/><a id="between"/> and text.</p><p><img src="a.png"/><br/></p>
<p><img src="a.png"/><img src="d.gif"/></p><div><img src="a.png"/><span> </span></div>
<div><b><img src="missing.png" alt="unknown, alone"/></b></div><p class="gone"><img src="a.png"/></p>
<div><img class="gone" src="a.png"/>Text after a hidden picture.</div>
<div class="first"><img src="a.png" alt="where a first letter waits"/></div>
<div><span class="drop"><img src="a.png" alt="D"/></span></div>
<h2>Languages</h2>
<p>English, <span xml:lang="fr">fran&ccedil;ais, <i xml:lang="la">lingua latina</i>, encore</span>,
<span lang="en-GB">the book's own</span>, <span xml:lang="de"> </span><span xml:lang="it">  </span>and
<span xml:lang="el">&epsilon;&lambda;&lambda;&eta;&nu;&iota;&kappa;&#940;</span>.</p>
<p xml:lang="fr">Tout en fran&ccedil;ais.</p>
<h2>Quotations</h2>
<p>He said <q>go <q>now</q></q>, <q xml:lang="de">ja <q>nein</q></q>, <q xml:lang="ja">A</q><q/>.</p>
<p><q class="plainq">The book's own marks</q>; <span class="noq"><q>none <q class="yesq">inner</q></q></span>.</p>
<div class="opens"><p>Open before one paragraph</p><p class="closes">and closed after another.</p></div>
<p class="closes">Nothing to close.</p><p class="deeper"><q>Inner marks</q></p><p class="first"><q>Dropped.</q></p>
<p><q class="gone">hidden</q><a href="#n1"><q>in a link</q></a> <br class="opens"/><img class="opens" alt="i"/></p>
<h2>How text is set</h2>
<p>Plain, <b>bold, <i>bold italic,</i></b> <span class="sc">small capitals</span>, x<sup>2</sup>, H<sub>2</sub>O,
<span class="big">bigger</span>, <code>code</code>, <span class="u">under<b>lined</b></span>.</p>
<h2 class="big">A <small>heading</small></h2>
<p class="not">What a sheet says text is not: <b class="not">bold</b>, <i class="not">italic</i>,
x<sup class="level">2</sup>, <b>and bold all the same</b>.</p><h2 class="not">Nor a heading</h2>
<h2>Capitals</h2>
<p class="first">The first letter is dropped by its rule.</p>
<p class="first">&ldquo;Quoted,&rdquo; with the mark before it.</p>
<p class="first">&ldquo;&lsquo;Two marks.</p><p class="first">&ldquo;&lsquo;&rsquo;Three marks are too many.</p>
<p class="first">1900 began with a digit.</p><p class="first">&hellip;and this with neither.</p>
<p class="first"> <b> W</b>hite space before it, and bold.</p><p class="first">&ldquo;<b>M</b>ark and letter set apart.</p>
<p class="first"><img src="i.png" alt="I"/><a id="after-picture"/>A picture first.</p><p class="first"><br/>A line end first.</p>
<p class="first" id="lettered"><a id="in-letter"/>&ldquo;<a id="after-mark"/>An id before the letter.</p>
<p class="first">&Eacute;cole, <span xml:lang="el">&Omega;</span>.</p><p class="first">&Omega;&mu;&#941;&gamma;&alpha;.</p>
<p class="first">&#1046;ivago.</p><p class="first">&times; is no letter.</p><p class="first">I</p><p class="first">&ldquo;</p>
<p class="first">&laquo;Guillemets&raquo;.</p><p class="first">&iquest;Qu&eacute;?</p><p class="first">'Plain' marks.</p>
<p class="first">&mdash;A dash is no mark.</p><p class="first"><span class="drop">B</span>oth ways at once.</p>
<p class="raised">Raised: a first letter that is not floated.</p>
<div class="first"><p>The first block inside what has the rule.</p><p>Not the second.</p></div>
<p><span class="drop">T</span>he letter is in a floated element.</p>
<p><span class="drop">&ldquo;T</span>he mark is with it.</p><p><span class="drop">T </span>he white space is not.</p>
<p><span class="drop">Th</span>e two letters are not a capital.</p><p><span class="drop">7</span> is no letter.</p>
<p><span class="drop">&ldquo;</span>A mark alone.</p><p><span class="drop"></span>Nothing floated.</p>
<p><span class="drop"><img src="j.png" alt="J"/></span>ust a picture.</p>
<p><img class="drop" src="k.png" alt="K"/>A picture floated itself.</p>
<p><span class="drop"><img src="l.png" alt="L"/>x</span>A picture and more.</p>
<p><span class="drop"><img src="m.png" alt="a text of more than sixty-four bytes standing for a picture, which is not held"/>
</span>Too long.</p><p><span class="drop"><img src="n.png" alt="N"/><img src="o.png" alt="O"/></span>Two pictures.</p>
<p><span class="drop" id="on-drop">D<a id="in-drop"/></span>ropped, with ids.</p>
<p><span class="drop">E<br/></span>A line end in it.</p><p><span class="drop">F</span></p>
<p><span class="drop"><b>&ldquo;</b>G</span>Set apart.</p><div><span class="drop">H<p>A block inside.</p></span></div>
<p><span class="drop gone">X</span><span class="drop">Y</span>After something hidden.</p>
<p><span class="drop">&Auml;</span>hnlich, <span class="drop">Z</span> not at the start.</p>
<p><span class="drop">&#7842;</span> and <span class="drop">&#7944;</span>: further alphabets.</p>
<h2>Capitals that are floated pictures</h2>
<div class="drop"><img src="a.png" alt="A"/></div><p>LICE: the picture is the paragraph's capital.</p>
<div class="drop" id="floated-block"> <img src="a.png" alt="&#8220;C" id="floated-picture"/> <a id="in-floated"/></div>
<a id="between-blocks"/> <div id="takes-it"> URIOUSER: marks, white space and ids.</div>
<div class="drop"><img src="a.png" alt="&#8220;&#8216;T"/></div><p><b>HEY</b> were two marks.</p>
<div class="drop"><img src="a.png" alt="&#8220;&#8216;&#8217;T"/></div><p>Three marks are too many.</p>
<div class="drop"><img src="a.png" alt="Gryphon"/></div><p>A word is no letter.</p>
<div class="drop"><img src="a.png" alt="7"/></div><p>Nor is a digit.</p>
<div class="drop"><img src="a.png" alt=""/></div><p>Nor nothing.</p><div class="drop"><img src="a.png"/></div><p>Nor none.</p>
<div class="drop"><img src="a.png" alt="B"/></div><h3 id="heading-after">A heading takes none.</h3>
<div class="drop"><img src="a.png" alt="D"/></div><ul><li>Nor a list item.</li></ul>
<div class="drop"><img src="a.png" alt="E"/></div><a id="before-picture"/><p><img src="b.png" alt="x"/>Nor what a picture begins.</p>
<div class="drop"><img src="a.png" alt="F"/></div><p><br/>Nor what a line end begins.</p>
<div class="drop"><img src="a.png" alt="G"/></div><p class="first">Nor what has a first letter.</p>
<div class="drop"><img src="a.png" alt="H"/></div><p><span class="drop">N</span>or what begins floated.</p>
<div class="drop"><img src="a.png" alt="I"/></div><p class="drop">Nor a floated paragraph.</p>
<div class="drop"><img src="a.png" alt="J"/></div><table><tr><td>Nor a cell.</td></tr></table>
<table><tr><td><div class="drop"><img src="a.png" alt="K"/></div><p>Nor in a cell.</p></td></tr></table>
<div class="drop"><a href="#one"><img src="a.png" alt="L"/></a></div><p>Nor a picture in a link.</p>
<a href="#one"><div class="drop"><img src="a.png" alt="M"/></div><p>Nor in a link around both.</p></a>
<div class="drop"><a id="anchor-only"><img src="a.png" alt="N"/></a></div><p>OT a link: an anchor.</p>
<div class="drop"><img src="a.png" alt="O"/></div><div class="drop"><img src="a.png" alt="P"/></div><p>NLY the second.</p>
<div class="drop"><img src="a.png" alt="Q"/></div><p></p><p class="gone">Hidden.</p><p>UIET blocks between.</p>
<div class="drop"><img src="a.png" alt="R"/>x</div><p>Text beside the picture.</p>
<div class="drop"><img src="a.png" alt="S"/><br/></div><p>A line end beside it.</p>
<div class="drop"><img src="a.png" alt="T"/><img src="a.png" alt="U"/></div><p>Two pictures.</p>
<div class="drop first"><img src="a.png" alt="V"/></div><p>A first letter of its own.</p>
<pre class="drop">  <img src="a.png" alt="W"/></pre><p>White space as written before it.</p>
<div class="drop"><img src="absent.png" alt="X"/></div><p>YLEM: a picture the book lacks.</p>
<div class="drop"><img src="a.png" alt="&#201;"/></div><p>COLE.</p><div class="drop"><img src="a.png" alt="Z"/></div>
<h2>Pictures alone on a line</h2>
<h3 id="headpiece" class="spaced"><a id="in-heading"/><img src="a.png" alt="a headpiece"/><br/><br/>A TITLE</h3>
<h3><img src="a.png" alt="with a caption"/> A caption<br/><br/>NOT ALONE</h3>
<h3><img src="a.png" alt="all of its heading"/></h3><h3> <img src="b.png" alt="and a line end"/> <br/> </h3>
<p class="spaced">Before.<br/><a id="before-it"/> <img src="a.png" alt="between two lines"/> <a id="after-it"/> <br/>
<a id="at-rest"/>After.</p>
<p>Text, then<br/><img src="a.png" alt="the last line"/></p>
<p><img src="a.png" alt="one"/><br/><img src="b.png" alt="two"/><br/><img src="a.png" alt="three"/><br/>
<a id="nothing-follows"/></p><p>The block after has that id.</p>
<p><br/><img src="a.png" alt="after an empty line"/><br/>x</p>
<p class="pl">One
<img src="a.png" alt="lines kept"/>
Two</p>
<p>One<br/><img src="a.png" alt="text beside"/> and text<br/><img src="a.png" alt="two"/><img src="a.png"
alt="together"/><br/>x <img src="a.png" alt="ends a line"/><br/>x<br/><i><img src="a.png" alt="in italic"/></i></p>
<p>In a link<br/><a href="#one"><img src="a.png" alt="linked"/></a><br/>stays in its line.</p>
<p><a href="#one"><img src="a.png" alt="begins its block in a link"/></a><br/>After the link.</p>
<p><a href="#one"><img src="a.png" alt="and the link goes on"/><br/>In the link no more.</a></p>
<p>A link opens after<br/><img src="a.png" alt="before a link"/><a href="#one"><br/>and holds this.</a></p>
<p><a href="#one"><img src="a.png" alt="one link"/></a><a href="#one"><br/>A second link settles it.</a></p>
<p><img src="a.png" alt="alone"/><br/><a href="#one"></a><a id="in-nothing"/></p><p>After a link that held nothing.</p>
<p class="first">First letter<br/><img src="a.png" alt="later, where a first letter is"/><br/>and none here.</p>
<p><span class="drop">F</span>loated start<br/><img src="a.png" alt="later"/><br/>goes on.</p>
<p class="first"><img src="a.png" alt="first where a first letter is"/><br/>x</p>
<ul><li>An item<br/><img src="a.png" alt="in an item"/><br/>stays.</li></ul>
<table><tr><td><p>A cell<br/><img src="a.png" alt="in a cell"/><br/>stays.</p></td></tr></table>
<pre>As written
<img src="a.png" alt="in a pre"/>
stays.<br/><img src="a.png" alt="after a br in a pre"/><br/>  goes.</pre>
<div class="drop"><img src="a.png" alt="A"/></div><p>FTER a capital<br/><img src="a.png" alt="later"/><br/>goes on.</p>
<blockquote><p class="spaced"><img src="a.png" alt="margins kept"/><br/>In a quotation.</p></blockquote>
<h2>Links</h2>
<p>To <a href="blocks.xhtml#b1">another chapter</a>, <a href="#one">this one</a>, <a href="written.xhtml">its start</a>,
<a href="?q=1">itself</a>, <a href="#">its start again</a>, <a href="../text/no-such-chapter.xhtml#x">a chapter the
book has not got</a>, <a href="%2E/blocks.xhtml#%62%3">escapes</a>, <a href=" #one ">white space round it</a>,
<a xlink:href="#one">a prefix</a>, <A HREF="#one">capitals</A>.</p>
<p>Out: <a href="https://example.com/#x">the web</a>, <a href="mailto:a@example.com">mail</a>, <a href="a.png">a
picture</a>, <a href="gone.xhtml#x">nothing</a>, <a href="//host/a">another host</a>.</p>
<p>Notes<a epub:type="noteref" href="#n1">1</a>, <sup><a href="#n2">2</a></sup>, <a href="#n3"><sup>3</sup></a>,
<a role="doc-noteref" href="#n4">4</a>, <a href="empty.xhtml#n5">5</a>, <a class="up" href="#n6">6</a>,
<a ops:type="biblioref noteref" href="#n7">7</a>; not: <a type="noteref" href="#x">no prefix</a>, <a href="#x">raised
<sup>later</sup></a>, <a epub:type="noterefs" href="#x">another word</a>.</p>
<p>Edges: <a href="#one">  spaced  </a>out, <a href="#one">outer <a href="#p1">inner</a> on</a>, <a href="#one"></a>
<a href="#one"> </a>, <a href="">none</a>, <a href="  ">blank</a>, <a name="named-link">named</a>,
<a class="gone" href="#one">hidden</a>, <a href="#one"><b>bold</b> first</a>, <a href="#one">a<br/>line end</a>,
<a href="#one"><br/>after a line end</a>.</p>
<a href="#one"><p>A link around blocks.</p><p>The second is none.</p></a>
<div><a href="#one"><img src="a.png" alt="a linked picture, alone"/></a></div>
<p><a href="#one"> <img src="a.png" alt="linked, with white space"/> </a> </p>
<p>In a line <a href="#one"><img src="a.png" alt="linked"/></a>.</p>
<p><a href="#one"><img src="a.png" alt="first"/></a><a href="#p1"> </a></p>
<p><a href="#one"><img src="a.png" alt="then"/></a><a href="#p1">text</a></p>
<p class="first"><a href="#one">The</a> letter in a link.</p>
<p class="first">&ldquo;<a href="#one">T</a>he mark before it.</p>
<p class="first"><a href="#one">&ldquo;</a>The mark alone in it.</p>
<p class="first"><a href="#one">&ldquo;</a><a href="#p1">A</a>nother link after.</p>
<p><span class="drop"><a href="#one">A</a></span>nd floated.</p>
<p><span class="drop"><a href="#one">&ldquo;</a>B</span>ut the mark alone.</p>
<p><span class="drop"><a href="#one"><img src="a.png" alt="P"/></a></span>icture.</p>
<pre>  <a href="#one">  in pre  </a>  </pre>
<h3><a href="blocks.xhtml">A heading</a></h3>
<p><a href="#"""
    + "p" * 255
    + """">the longest place kept</a>, <a href="#"""
    + "p" * 256
    + """">one too long</a>, <a href="https://example.com/#"""
    + "p" * 300
    + """">and out of the book</a>.</p>
<ol><li><ul><li>Nested, with the outer item's marker</li></ul></li><li></li><li/><li> <hr/> </li><li>After empty items</li></ol>
<h2>What is nothing</h2>
<p class="gone">Nothing <b>at all</b> &nosuchname; <img src="q.png" alt="q"/><br/></p><p hidden="">Nor this.</p>
<p>Before <span class="gone"> hidden </span> after.</p>
<hr id="rule"/><hr/><hr>Inside <b id="in-rule">a rule</b><br/><img src="r.png" alt="r"/> </hr><p>After the rules.</p><i>Text in no block of its own</i> <b>and more.</b><a id="last"/>
</body></html>
"""
).encode("utf-8")

CONTAINER = (b'<container><rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/>'
             b'</rootfiles></container>')


def random_document(rng: random.Random) -> bytes:
    """Makes a document for the sheets that styles_tool.random_sheet() makes, with text that exercises the
    importer's rules."""
    names = ["div", "p", "span", "h1", "h3", "ul", "ol", "li", "blockquote", "i", "b", "sup", "small", "u", "code",
             "pre", "pre", "td", "center", "dd", "hr", "br", "br", "wbr", "img", "img", "a", "DIV", "section", "BR",
             "IMG",
             "image", "table", "tr", "th", "tbody", "q", "q", "Q", "svg"]
    words = ["", "", " ", "\n", " words ", "x", " and more\tof them ", "&#160;", "&amp;", "\n  \n", "&nbsp;",
             "&ldquo;", "&ldquo;T", "A", " B", "&Eacute;", "9", "&nosuch;", "  indented\n   lines\n", "&mdash;",
             "&#937;", " \t ", "* * *", "&#8226;", "The quick brown fox", "caf&eacute;", "x" * 40, " " * 70 + "y",
             "e\u0301", "&#x301;", "\u0308", "o\u0308\u0323", "\u2329", "stra\u00dfe", " \u01c6", "don't ", "-x",
             "\u0130", "\u03a3", "\u00ad"]
    count = 0

    def element(depth: int) -> str:
        nonlocal count
        if rng.random() < 0.06:
            # A picture with a line end before it or after it, or both: alone on its line, or not.
            count += 1
            return (rng.choice(["<br/>", "<br/>", "", "x<br/>", "<br/> "]) +
                    rng.choice(["<img src='a.png' alt='A'/>", "<img alt='on a line'/>", f"<img id='line{count}'/>",
                                "<a href='#n1'><img src='a.png'/></a>", "<i><img alt=''/></i>"]) +
                    rng.choice(["<br/>", "<br/>", "", " <br/>x", f"<a id='after{count}'/><br/><br/>", " x"]))
        name = rng.choice(names)
        text = "<" + name
        if rng.random() < 0.5:
            text += " class='" + rng.choice(["a", "b", "c", "a b", "c a", ""]) + "'"
        if rng.random() < 0.15:
            text += " xml:lang='" + rng.choice(["en", "fr", "de", "EN", "en-gb", "", "ja", "de-CH", "sv", "fr-CA",
                                                "zh-TW", "zh-Hans-TW", "pt-PT", "pt-BR"]) + "'"
        if rng.random() < 0.25:
            count += 1
            text += f" id='{rng.choice(['n', 'id', '', 'a b'])}{count}'"
        if rng.random() < 0.1:
            text += " name='named'"
        if name == "a" and rng.random() < 0.7:
            text += " href='" + rng.choice(["#n1", "#", "", " ", "written.xhtml#one", "random-3.xhtml#x", "?q",
                                            "https://example.com/", "a.png", "gone.xhtml", "#%41b", "empty.xhtml",
                                            "blocks.xhtml#" + "q" * 256]) + "'"
        if name == "a" and rng.random() < 0.3:
            text += " " + rng.choice(["epub:type='noteref'", "role='doc-noteref'", "epub:type='other'",
                                      "type='noteref'"])
        if name != "a" and rng.random() < 0.08:
            text += " " + rng.choice(["epub:type='footnote'", "role='doc-endnote'", "epub:type='endnotes'",
                                      "epub:type='rearnote note'"])
        if name in ("td", "th") and rng.random() < 0.3:
            text += " " + rng.choice(["rowspan", "colspan"]) + "='" + rng.choice(["2", "3", "0", "x", "300"]) + "'"
        if name in ("img", "IMG") and rng.random() < 0.7:
            text += " alt='" + rng.choice(["", "A", "a picture", "&#201;", "x" * 70]) + "'"
        if name in ("img", "IMG", "image") and rng.random() < 0.8:
            text += (" src='" if name != "image" else " xlink:href='") + rng.choice(
                ["a.png", "../pictures/in-spine.png", "missing.png", "pics%20x/c.svg", "", "e.webp"]) + "'"
        if name in ("img", "IMG", "image") and rng.random() < 0.3:
            text += f" {rng.choice(['width', 'height'])}='" + rng.choice(["10", "5.5px", "25%", "x", " 3 "]) + "'"
        if rng.random() < 0.2:
            text += " style='" + rng.choice(["font-size: 2em; margin: 1em", "display: block", "float: left",
                                             "float: left", "display: inline", "display: none", "font-weight: bold",
                                             "page-break-after: always", "display: list-item",
                                             "white-space: pre-line", "white-space: pre-wrap",
                                             "white-space: normal", "letter-spacing: 0.1em",
                                             "letter-spacing: -1px"]) + "'"
        text += ">" + rng.choice(words)
        for _ in range(rng.choice([0, 0, 1, 2, 3]) if depth < 7 else 0):
            text += element(depth + 1) + rng.choice(words)
        return text + "</" + name + ">"

    return ('<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "x.dtd">\n<html' +
            rng.choice(["", " lang='en'", " xml:lang='fr'"]) + "><head><title>t</title>" +
            "<link rel='stylesheet' href='random.css'/></head><body class='" + rng.choice(["", "a", "b"]) + "'>" +
            rng.choice(words) + "".join(element(2) + rng.choice(words) for _ in range(rng.randrange(1, 7))) +
            "</body></html>").encode()


# What closes a document that cut_short() cuts short: the body and the html, the two elements open there.
CLOSING = b"</body></html>"


def cut_short(document: bytes, rng: random.Random) -> tuple[bytes, bytes, int]:
    """Returns a document that goes wrong where one of the body's direct children begins, in the document's second
    half; the same document with the two elements that are open there closed instead; and where a parser finds that
    the first document goes wrong. With nothing but the body open there, whatever ends at that point ends the same
    way in both."""
    open_elements: list[str] = []
    places: list[int] = []
    parser = xml.parsers.expat.ParserCreate()

    def start(name: str, _attributes: dict) -> None:
        if len(open_elements) == 2 and open_elements[1] == "body":
            places.append(parser.CurrentByteIndex)
        open_elements.append(name)

    parser.StartElementHandler = start
    parser.EndElementHandler = lambda _name: open_elements.pop()
    parser.Parse(document, True)
    expect(len(places) > 0, "a document with nothing in its body cannot be cut short")
    at = places[rng.randrange(len(places) // 2, len(places))]

    wrong = document[:at] + b"<<"
    parser = xml.parsers.expat.ParserCreate()
    try:
        parser.Parse(wrong, True)
    except xml.parsers.expat.ExpatError:
        pass
    else:
        raise Failure("Python's expat reads a document that was cut short to its end")
    return wrong, document[:at] + CLOSING, parser.ErrorByteIndex


def run(*command: str) -> list[str]:
    result = subprocess.run(command, capture_output=True, check=False)
    expect(result.returncode == 0, f"{command[1:]} exited with {result.returncode}: {result.stderr[-300:]!r}")
    expect(result.stdout.endswith(b"\n"), f"{command[1:]}: the last line has no line end")
    return result.stdout.decode("latin-1").split("\n")[:-1]


def figures_of(line: str) -> tuple[int, str, dict]:
    """Parses a line of `bn-bundle import` into the chapter's number, its state, and the other figures by name."""
    head, _, path = line.partition(" path=")
    words = head.split(" ")
    expect(len(words) > 3 and words[0] == "chapter", "bn-bundle import printed a line that is not a chapter's: "
           f"{line!r}")
    said = dict(word.split("=", 1) for word in words[3:])
    said["path"] = path
    return int(words[1]), words[2], said


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    tool, css = (str(Path(argument).resolve()) for argument in sys.argv[1:3])
    work = Path(sys.argv[3]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        known = css_tool.known_families(css)
        rng = random.Random(20261127)

        # The book: its documents, each with what the second working-out is to be given for it.
        files = {b"META-INF/container.xml": CONTAINER, b"text/import.css": SHEET,
                 b"text/blocks.css": blocks_tool.SHEET, b"pictures/in-spine.png": b"not looked at"}
        blocks_document = blocks_tool.DOCUMENT.replace(
            b"<head><title>A title</title>", b'<head><title>A title</title><link rel="stylesheet" href="blocks.css"/>')
        expect(blocks_document != blocks_tool.DOCUMENT, "the document written for the blocks test lacks the expected "
               "head")
        whole = {b"text/written.xhtml": DOCUMENT, b"text/blocks.xhtml": blocks_document,
                 b"text/empty.xhtml": b"<html><head><title>Nothing</title></head><body> <div> </div> </body></html>",
                 b"text/own-style.xhtml": (b"<html><head><style>p { text-align: center } b { display: block }</style>"
                                           b"</head><body><p>One <b>two</b> three</p></body></html>")}
        randoms = 60
        for number in range(randoms):
            whole[f"text/random-{number}.xhtml".encode()] = random_document(rng)
            files[f"text/random-{number}.css".encode()] = styles_tool.random_sheet(rng)
        for name in list(whole):
            if name.startswith(b"text/random-"):
                whole[name] = whole[name].replace(b"random.css", name[5:-6] + b".css")
        files.update(whole)

        # Documents that go wrong partway: the one written for the test, and some of those made at random.
        wrong: dict[bytes, tuple[bytes, int]] = {}
        for number, name in enumerate([b"text/written.xhtml"] + [f"text/random-{at}.xhtml".encode() for at in
                                                                 range(0, randoms, 5)]):
            files[f"text/cut-{number}.xhtml".encode()], closed, where = cut_short(whole[name], rng)
            wrong[f"text/cut-{number}.xhtml".encode()] = (closed, where)
        files[b"text/not-xml.xhtml"] = b"This is not XML at all. <"
        files[b"text/wrong-at-once.xhtml"] = b"<html><head><title>T</title></head><body><<</body></html>"

        documents = [name for name in files if name.endswith(b".xhtml")]
        rng.shuffle(documents)
        spine = documents[:]
        spine.insert(rng.randrange(len(spine)), b"text/no-such-chapter.xhtml")
        spine.insert(rng.randrange(len(spine)), b"pictures/in-spine.png")
        items = [(name, "image/png" if name.endswith(b".png") else "application/xhtml+xml") for name in spine]
        # Pictures besides those in the spine: one of each kind, some listed twice and one listed under another kind,
        # one that the book lacks, and a file whose kind is not a picture's.
        items[3:3] = [(b"text/a.png", "image/png"), (b"pictures/b.jpg", "image/jpeg")]
        items += [(b"text/pics x/c.svg", "image/svg+xml"), (b"d.gif", "image/gif"), (b"text/e.webp", "image/webp"),
                  (b"text/a.png", "image/png"), (b"text/absent.png", "image/png"), (b"d.gif", "image/jpeg")]
        for name, kind in items:
            if kind.startswith("image/") and name not in (b"text/absent.png", b"pictures/in-spine.png"):
                files[name] = b"not looked at"
        # Real pictures, of each kind whose size the importer reads; the one in the spine is not a picture at all.
        drawing_rng = random.Random(4)
        files[b"text/a.png"] = png_tool.made_up(drawing_rng)
        files[b"pictures/b.jpg"] = jpeg_tool.made_up(drawing_rng)
        files[b"text/pics x/c.svg"] = b'<svg xmlns="http://www.w3.org/2000/svg" width="45" height="12"><rect/></svg>'
        files[b"d.gif"] = b"GIF89a" + (300).to_bytes(2, "little") + (2).to_bytes(2, "little") + b"\x80\x00\x00"
        manifest = "".join(f'<item id="i{number}" href="{quote(name.decode())}" media-type="{kind}"/>'
                           for number, (name, kind) in enumerate(items))
        ids = {name: number for number, (name, _) in reversed(list(enumerate(items)))}
        # Each picture's number: its place among the manifest's pictures, the first place for a file listed twice.
        pictures: dict[bytes, int] = {}
        place = 0
        for name, kind in items:
            if kind in PICTURE_TYPES:
                pictures.setdefault(name, place)
                place += 1
        # Each picture's size, by its number: the size of the file that the first item with that number names, read
        # as that item's kind.
        sizes: dict[int, tuple[int, int]] = {}
        place = 0
        for name, kind in items:
            if kind in PICTURE_TYPES:
                if pictures[name] == place:
                    size = picture_size(files.get(name), kind)
                    if size is not None:
                        sizes[place] = size
                place += 1
        # Two documents that the spine sets aside, so that a link to either is a note's reference; and each
        # chapter's number, which a link records, with whether the chapter is one of them.
        aside = {b"text/empty.xhtml", b"text/own-style.xhtml"}
        chapters: dict[bytes, tuple[int, bool]] = {}
        for number, name in enumerate(spine):
            chapters.setdefault(name, (number, name not in aside))
        files[b"content.opf"] = (
            '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata '
            'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>A book to import</dc:title>'
            '<dc:language>en-GB</dc:language></metadata><manifest>' + manifest + '</manifest><spine>' +
            "".join(f'<itemref idref="i{ids[name]}"' + (' linear="no"' if name in aside else '') + '/>'
                    for name in spine) + '</spine></package>').encode()
        book = work / "book.epub"
        sheets_tool.write_book(book, files, rng)

        bundle = work / "book.bundle"
        run(tool, "make", str(book), str(bundle), "--written", "1795000000")
        said = run(tool, "import", str(book), str(bundle), "all")
        expect(len(said) == len(spine) + 1 and said[-1].startswith("memory "),
               f"bn-bundle import printed {len(said)} lines for {len(spine)} chapters")

        finder = sheets_tool.Book(files, files.__getitem__)
        lines = dropped = left_out = 0
        states: dict[str, int] = {}
        on_lines = 0  # Pictures alone on their lines, in the documents made at random.
        for number, name in enumerate(spine):
            which, state, figures = figures_of(said[number])
            expect(which == number, f"chapter {number}: bn-bundle import printed the line for chapter {which}")
            states[state] = states.get(state, 0) + 1
            what = f"chapter {number} ({name.decode()})"
            if name == b"text/no-such-chapter.xhtml":
                expect((state, figures["reason"]) == ("refused", "no-file"), f"{what}: {said[number]!r}")
                continue
            if name.endswith(b".png"):
                expect((state, figures["reason"]) == ("no-document", "none"), f"{what}: {said[number]!r}")
                continue
            if name in (b"text/not-xml.xhtml", b"text/wrong-at-once.xhtml"):
                expect((state, figures["reason"]) == ("refused", "not-XML"), f"{what}: {said[number]!r}")
                continue
            expect(figures["path"] == name.decode(), f"{what}: bn-bundle import reports the path {figures['path']!r}")

            document, where = wrong.get(name, (files[name], None))
            listed, _, own = finder.sheets_of(name)
            sheets = [finder.contents(sheet) for sheet in listed if sheet != sheets_tool.OWN_STYLE] + own
            # The importer never reaches the end tags that close a document cut short, so the elements they close
            # generate nothing after their content.
            closed_at = None if where is None else len(document) - len(CLOSING)
            chapter = Chapter(sheets, document, known, b"en-GB", name, pictures, sizes, chapters, closed_at)
            on_lines += chapter.pictures_on_lines if name.startswith(b"text/random-") else 0
            expected = chapter.lines
            if where is not None and not chapter.made:
                # The importer read none of it before it failed.
                expect((state, figures["reason"]) == ("refused", "not-XML"), f"{what}: {said[number]!r}")
                continue
            if where is not None:
                expected[0] = f"chapter cut-short {REASONS.index('not-XML')} {where}"
            expect((state, figures["reason"]) == (("whole", "none") if where is None else ("cut-short", "not-XML")),
                   f"{what}: {said[number]!r}")

            got = [line for line in run(tool, "chapter", str(bundle), str(number)) if not line.startswith("#")]
            for at, (mine, theirs) in enumerate(zip(got, expected)):
                if mine != theirs:
                    raise Failure(f"{what}: line {at + 1} is {mine!r}, and the second computation has {theirs!r}; "
                                  f"the lines before it are {got[max(0, at - 8):at]!r}")
            expect(len(got) == len(expected), f"{what}: bn-bundle prints {len(got)} lines, and the second "
                   f"computation has {len(expected)}; bn-bundle's continue with {got[len(expected):][:6]!r} and the "
                   f"second computation's with {expected[len(got):][:6]!r}")
            theirs = {key: str(value) for key, value in chapter.figures.items()}
            expect({key: figures.get(key) for key in theirs} == theirs,
                   f"{what}: bn-bundle import reports {figures}, and the second computation has {theirs}")
            expect(figures["cascade_too_deep"] == "0", f"{what}: the cascade left elements out")
            lines += len(got)
            dropped += chapter.figures["dropped"]
            left_out += chapter.figures["left_out"]
            if name == b"text/written.xhtml":
                expect(chapter.figures["dropped"] >= 24 and chapter.figures["entities_left_out"] == 3 and
                       chapter.figures["held_left_out"] == 6 and chapter.figures["languages"] >= 6 and
                       chapter.said_not >= 6 and chapter.ornaments_unspaced >= 30,
                       f"the document written for the test covers too few cases: {chapter.figures}, "
                       f"{chapter.said_not} runs of text for which a sheet stated what the text is not, "
                       f"{chapter.ornaments_unspaced} blanks and ornaments without the spacing of their text")
                # It shows every picture that the package numbers, and pictures that stand and are sized in each way.
                shown = [line.split(" ") for line in got if line.startswith("picture ")]
                declared = {" ".join(words[3:9]) for words in shown}
                expect({int(words[1]) for words in shown} - {NO_PICTURE} == set(pictures.values()) and
                       {words[2] for words in shown} == {"0", "1"} and len(declared) >= 9 and
                       chapter.figures["pictures_alone"] >= 7 and chapter.figures["pictures_unknown"] >= 20 and
                       chapter.figures["pictures_sized"] == len(sizes) == 4 and
                       chapter.pictures_carried >= 8 and chapter.pictures_not_carried >= 10 and
                       chapter.pictures_on_lines >= 20,
                       f"the document written for the test has too few pictures: {chapter.figures}, "
                       f"{chapter.pictures_on_lines} more blocks for pictures alone on their lines, "
                       f"{chapter.pictures_carried} floated pictures that are the next paragraph's drop cap and "
                       f"{chapter.pictures_not_carried} that could be and are not, it shows the "
                       f"numbers {sorted({int(words[1]) for words in shown})} of {sorted(pictures.values())}, "
                       f"{len(declared)} sizes declared")
                # It also has links of every kind, some to places and some not, and one to a place whose name is too
                # long.
                linked = [line for line in got if line.startswith("link ")]
                expect(chapter.figures["links"] >= 40 and chapter.figures["links_to_notes"] >= 7 and
                       chapter.figures["links_outside"] >= 6 and chapter.places_left_out == 1 and
                       len({line.split(" ")[2] for line in linked}) >= 4 and
                       any(len(line.split(" ")) == 3 for line in linked),
                       f"the document written for the test has too few links: {chapter.figures}, "
                       f"{chapter.places_left_out} places whose names are too long")
                # It has the marks of quotations nested in each other, in English, German and Japanese.
                quoted = ("text He said “go ‘now’”, ", "text „ja ‚nein‘“",
                          "text 「A」")
                expect(all(any(line.startswith(text.encode("utf-8").decode("latin-1")) for line in got)
                           for text in quoted),
                       f"the document written for the test lacks the expected quotation marks: "
                       f"{[line for line in got if 'said' in line]!r}")
        expect(states.get("whole") == len(whole) and states.get("cut-short", 0) > len(wrong) // 2 and
               states.get("no-document") == 1 and sum(states.values()) == len(spine),
               f"the chapters' states differ from the expected ones: {states}")
        expect(dropped > 20 and left_out > 20, f"too few cases of text dropped or left out: {dropped} dropped, "
               f"{left_out} left out")

        # A chapter imported by itself is the same as when it was imported among the others, and so is a second import.
        # The documents made at random have pictures alone on their lines too, among elements of every kind.
        expect(on_lines >= 40, f"the documents made at random have {on_lines} pictures alone on their lines")
        alone = work / "alone.bundle"
        run(tool, "make", str(book), str(alone), "--written", "1795000000")
        number = spine.index(b"text/written.xhtml")
        # How many steps the import took depends on what the importer read of the book's sheets before it, which is
        # nothing here.
        def but_steps(line: str) -> str:
            return " ".join(word for word in line.split(" ") if not word.startswith("steps="))

        for _ in range(2):
            again = run(tool, "import", str(book), str(alone), str(number))
            expect(but_steps(again[0]) == but_steps(said[number]),
                   f"imported alone: {again[0]!r}; with the others: {said[number]!r}")
            expect(run(tool, "chapter", str(alone), str(number)) == run(tool, "chapter", str(bundle), str(number)),
                   "a chapter imported alone differs from the same chapter imported among the others")

        # With a table of rules too small for the book's sheets, the importer keeps the rules that each chapter can
        # use, and the chapters are the same: the whole bundle, byte for byte, where no chapter needs more than the
        # table holds. A chapter that does counts the rules it lost.
        rules_used = int(re.search(r" rules_used=(\d+) ", said[-1]).group(1))
        few = work / "few-rules.bundle"
        for size, at_least in ((rules_used - 1, 1), (rules_used * 2 // 3, 20)):
            run(tool, "make", str(book), str(few), "--written", "1795000000")
            chosen = run(tool, "import", str(book), str(few), "all", "--rules", str(size))
            counted = [figures_of(line)[2] for line in chosen[:-1]]
            lost = [at for at, figures in enumerate(counted) if figures["rules_left_out"] != "0"]
            chose = sum(figures["rules_chosen"] == "1" for figures in counted)
            expect(chose >= at_least and len(lost) * 4 <= chose,
                   f"with {size} bytes for the rules, {chose} chapters have only theirs, and {len(lost)} lost some")
            expect(lost or few.read_bytes() == bundle.read_bytes(),
                   f"with {size} bytes for the rules, and not {rules_used}, the bundle differs")
            imported = [at for at, line in enumerate(said[:-1]) if figures_of(line)[1] in ("whole", "cut-short")]
            for at in imported:
                expect(at in lost or run(tool, "chapter", str(few), str(at)) == run(tool, "chapter", str(bundle), str(at)),
                       f"with {size} bytes for the rules, and not {rules_used}, chapter {at} differs")
        none = run(tool, "import", str(book), str(few), str(number), "--rules", "40")
        expect(int(figures_of(none[0])[2]["rules_left_out"]) > 0, f"with 40 bytes for the rules: {none[0]!r}")
        for bad in ("0", "x", "65536", ""):
            expect(subprocess.run([tool, "import", str(book), str(few), "all", "--rules", bad], capture_output=True,
                                  check=False).returncode == 2, f"bn-bundle import accepts --rules {bad!r}")
        for bad in ("9999", "x", "-1", ""):
            expect(subprocess.run([tool, "import", str(book), str(alone), bad], capture_output=True,
                                  check=False).returncode == 1, f"bn-bundle import accepts the chapter {bad!r}")
        expect(subprocess.run([tool, "import", str(work / "no-such.epub"), str(alone), "all"], capture_output=True,
                              check=False).returncode == 1, "bn-bundle import accepts a missing book")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-bundle import agrees with the second computation: {lines} lines of {len(whole) + len(wrong)} "
          f"chapters, {randoms} of them made at random and {len(wrong)} cut short")
    return 0


if __name__ == "__main__":
    sys.exit(main())
