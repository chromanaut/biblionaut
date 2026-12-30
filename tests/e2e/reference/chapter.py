"""Computes, a second way, the chapter that the importer makes of a document
(epub/chapter_import.h).

The firmware reads a document once. It passes each piece of text to the segment
writer as it arrives, and holds back only a space, a little white space as
written, and a block's first characters. This module keeps the whole document,
with the results of the second implementations of element styles and blocks
(styles.py, blocks.py). It collects the contents of each block in a list, and
finds from that list which white space becomes a space, whether the block begins
with a drop cap, and where each id and link belongs.
"""

from __future__ import annotations

import html.entities
import re
import unicodedata

from support import expect

from . import css, css_cascade
from .blocks import Blocks, blockish, is_drawing, is_picture, name_of
from .jpeg import read_jpeg
from .png import read_png
from .sheets import folder_of, resolved
from .styles import ALIGNS, BITS, MARKERS, Generated, composed

BLANK = " \t\n\r\f"
FAMILIES = ("unset", "serif", "sans", "mono", "script", "other")
MOST_HELD = 64       # The most white space as written that the importer keeps before a block's first text.
MOST_FIRST = 64      # The most bytes of a drop cap's text, and the longest `alt` of a picture that can be a drop cap.
MOST_DROPPED = 3     # The most characters that a block records as its drop cap.
MOST_NAME = 255      # The longest id, and the longest `alt` of a picture.
MOST_LANGUAGE = 23   # The longest language tag that a segment keeps.
NO_PICTURE = 65535
PICTURE_TYPES = ("image/png", "image/jpeg", "image/gif", "image/svg+xml")
NO_SIZE = (0, 0, 0)
# Characters that do not end a word for `capitalize` if they are between two
# characters of it: apostrophes, periods, and middle dots. Elsewhere, each of
# them ends the word.
JOINERS = set("'.\u00b7\u2018\u2019\u2024\u2027\uff07\uff0e")


def word_role(ch: str) -> str:
    """Returns a character's role in a word, by its Unicode category: "word" (a
    letter, a digit, or a spacing mark), "joiner", "separator" (white space,
    punctuation, a symbol, or the zero width space), or "nothing" (a combining
    mark, the soft hyphen, or another character that formats text)."""
    category = unicodedata.category(ch)
    if ch in JOINERS:
        return "joiner"
    if ch == "\u200b":
        return "separator"
    if category in ("Mn", "Me", "Cf"):
        return "nothing"
    return "word" if category[0] in "LNM" else "separator"


def word_after(word: str, role: str) -> str:
    """Returns where the text is after a character: "outside" a word, "inside"
    one, or "joined", which is after a word's character and a joiner."""
    return {"word": "inside", "separator": "outside", "nothing": word,
            "joiner": "joined" if word == "inside" else "outside"}[role]


def in_case(text: str, transform: str, word: str) -> tuple[str, str]:
    """Returns `text` in the case that `text-transform` specifies, and the
    result of word_after() for its last character. `word` is that result for the
    text before it. It uses Python's case mapping of each character alone.
    `capitalize` changes to titlecase each letter that begins a word, if its
    uppercase form differs."""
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
    # The importer composes the text after it changes the case, because a letter
    # that becomes a letter and marks may compose again.
    return composed("".join(out)) if transform != "none" else text, word
PLAIN = (0, 0, 0, False, 0, 1000, 0)  # The style of a block's text before any style item.
MARKS = {0x22, 0x27, 0xA1, 0xAB, 0xBB, 0xBF, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2039, 0x203A}
# White space, and the signs that books set in rows as ornaments, with the
# characters of no width that may be among them. Before a block's first other
# character, these have no letter spacing.
ORNAMENTS = {*range(0x21), *map(ord, "*+-=_~"), 0xA0, 0xAD, 0xB7, *range(0x2000, 0x2016), *range(0x2020, 0x2030),
             0x2042, 0x2043, *range(0x204E, 0x2054), *range(0x2055, 0x2070), *range(0x2190, 0x2C00), 0x3000,
             *range(0xFE00, 0xFE10), 0xFEFF}
REASONS = ("none", "no-file", "unreadable", "not-XML", "no-memory")


def is_letter(ch: str) -> bool:
    """Returns whether the importer counts a character as a letter of the Latin,
    Greek, or Cyrillic alphabet."""
    code = ord(ch)
    return ("A" <= ch <= "Z" or "a" <= ch <= "z" or (0xC0 <= code <= 0x24F and code not in (0xD7, 0xF7)) or
            (0x370 <= code <= 0x3FF and code not in (0x37E, 0x387)) or
            (0x400 <= code <= 0x52F and not 0x482 <= code <= 0x489) or 0x1E00 <= code <= 0x1FFF)


def is_combining(ch: str) -> bool:
    """Returns whether a character is a combining mark, by its Unicode category."""
    return unicodedata.category(ch)[0] == "M"


def printable(data: bytes) -> str:
    return "".join(f"\\x{byte:02X}" if byte < 0x20 or byte == 0x5C else chr(byte) for byte in data)


def cut(data: bytes, most: int) -> bytes:
    """Returns as much of `data` as the importer keeps, without cutting a
    character."""
    if len(data) <= most:
        return data
    at = most
    while at > 0 and data[at] & 0xC0 == 0x80:
        at -= 1
    return data[:at]


def numbers(length: tuple) -> str:
    return ",".join(str(amount) for amount in length)


def attribute_length(value: str) -> tuple[int, int, int]:
    """Reads a picture's `width` or `height` attribute: a number of CSS pixels,
    with or without `px`, or a percentage. Either may have a fraction. Returns
    NO_SIZE for anything else."""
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
    if not digits or unit not in ("", "%") and css.lower(unit) != "px":
        return NO_SIZE
    parts = 64 if unit == "%" else 8
    amount = min(whole * parts + thousandths * parts // 1000, 32767)
    return (0, 0, amount) if unit == "%" else (0, amount, 0)


def picture_size(data: bytes | None, kind: str) -> tuple[int, int] | None:
    """Returns a picture's size in pixels, or None if there is no file or no
    readable size. It reads a PNG's or a JPEG's header with the second decoders
    (png.py, jpeg.py), a GIF's logical screen, and an SVG's `width` and
    `height`, which the tests write as plain numbers."""
    if data is None:
        return None
    if kind == "image/png":
        reading = read_png(data, rows_wanted=False)
        return reading.header[:2] if reading.header and all(reading.header[:2]) else None
    if kind == "image/jpeg":
        # A readable header gives a size, whether or not Biblionaut can draw the
        # picture.
        reading = read_jpeg(data, rows_wanted=False)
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
    """An imported document: the lines that `bn-bundle chapter` prints for it,
    and the counts of `bn-bundle import`."""

    def __init__(self, sheets: list[bytes], document: bytes, known: list, language: bytes, path: bytes = b"",
                 pictures: dict[bytes, int] | None = None, sizes: dict[int, tuple[int, int]] | None = None,
                 chapters: dict[bytes, tuple[int, bool]] | None = None, closed_at: int | None = None) -> None:
        # `closed_at` is where the test's added end tags begin, in a document
        # that stops being well-formed there.
        self.entities_left_out = 0
        # The document's path and folder, and the book's pictures and chapters
        # by their paths. Each chapter has its number and whether the spine
        # lists it as `linear`.
        self.path = path
        self.base = folder_of(path)
        self.pictures = pictures or {}
        self.pictures_written = self.pictures_unknown = self.pictures_alone = 0
        self.sizes = sizes or {}
        self.numbers: set[int] = set()  # The numbers of the book's pictures that the chapter shows.
        self.chapters = chapters or {}
        self.links = self.links_to_notes = self.links_outside = self.places_left_out = 0
        # The link that is open between two blocks, as {"element": which, "to":
        # the result of link_of(), "begun": whether the importer wrote its
        # start}, or None.
        self.link: dict | None = None

        def entity(name: str) -> str:
            # Returns the character for one of HTML's names, and an empty string
            # for any other name.
            code = 0x27 if name == "apos" else html.entities.name2codepoint.get(name)
            if code is None:
                self.entities_left_out += 1
                return ""
            return chr(code)

        # The importer writes the quotation marks that elements generate, in the
        # style of the text's language or else the book's. A tag that is too
        # long names no language.
        own = language.decode("utf-8") if len(language) <= MOST_LANGUAGE else ""
        self.blocks = Blocks(sheets, document, known, entity, css_cascade.bytes_as_text(own),
                                         closed_at)
        self.styles = self.blocks.styles
        self.own = css.lower(css_cascade.bytes_as_text(language.decode("utf-8")))
        self.held_left_out = self.ids_left_out = self.dropped = self.characters = 0
        # How many times run_of() received a style in which the book turned a
        # property off.
        self.said_not = 0
        self.ornaments_unspaced = 0

        # Every part of the document, in order, including hidden ones, which may
        # have ids.
        self.events: list[tuple] = []
        for element in self.styles.root:
            self.go(element, False)

        # Each block as a list of its contents, and then the importer's output
        # for it.
        self.made: list[dict] = []
        self.gather()
        # The number of blocks that head() has handled. If the last one was in a
        # cell, `in_cell` is the table and row of its outermost cell.
        # `row_first` and `table_first` are the blocks that began that row and
        # that table, and `first_row` is how many columns the table's first row
        # has.
        self.headed = 0
        self.in_cell: tuple | None = None
        self.row_first = self.table_first = self.first_row = 0
        # A floated block that contains only a picture of a letter waits for the
        # next block. If that block is a plain paragraph that begins with text,
        # the picture becomes its first character and its drop cap, and the
        # importer does not write the picture's block. Otherwise the importer
        # writes the picture's block unchanged. The ids between the two blocks
        # are at the start of the combined block in the first case, and of the
        # picture's block in the second.
        blocks, self.made = self.made, []
        written = []
        self.pictures_carried = self.pictures_not_carried = 0
        self.pictures_on_lines = 0
        at = 0

        def put(block: dict) -> None:
            # A block of the document becomes one block of the chapter, or
            # several if a picture is alone on one of its lines.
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
                              carried=picture, picture_kept=block["fact"]["keep_before"],
                              picture_note_start=block["fact"]["note_start"])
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

        # The languages, in the order in which style items first name them.
        named: list[int] = []
        for _, items, _ in written:
            for item in items:
                if item[0] == "style" and item[1][4] and item[1][4] not in named:
                    named.append(item[1][4])
        self.lines = [f"chapter whole 0 {len(document)}"]
        self.lines += ["language " + printable(self.styles.languages[number - 1].encode("latin-1")) for number in named]
        # The size of each of the book's pictures that the chapter shows, if it
        # can be read, in the order of the pictures' numbers.
        self.lines += [f"size {number} {self.sizes[number][0]} {self.sizes[number][1]}" for number in sorted(self.numbers)
                       if number in self.sizes and max(self.sizes[number]) <= 65535]
        for block, (head, items, ids) in zip(self.made, written):
            self.lines += self.tell(block, head, items, ids, named)
        self.lines += ["id " + printable(name) for name in self.after]
        # The importer does not write a link that opens after the last block. It
        # still counts the name of the link's place as left out if the name is
        # too long.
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
        """Appends the events of one element and everything inside it. It counts
        places as blocks.py does. `drawing` is whether the element is inside a
        drawing, in which text, line ends, and rules have no place."""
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
        # Every `a`, hidden or not, with its target if it is a link.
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
        # Hidden content has no place, except an `hr`, and a `br`, which ends the
        # line of an open block.
        shows_text = element.came["shows_text"]
        if name_of(element) in ("br", "hr") and not drawing:
            if at in blocks.begins:
                events.append(("begin", blocks.begins[at]))
            if name_of(element) == "br":
                events.append(("br",))
            at += 1
        if name_of(element) == "wbr" and not drawing and shows_text:
            events.append(("wbr", element))
        if is_picture(element) and element.came["shows_pictures"]:
            if at in blocks.begins:
                events.append(("begin", blocks.begins[at]))
            events.append(("picture", cut(attributes.get("alt", "").encode("utf-8"), MOST_NAME), element,
                           self.picture_of(element)))
            at += 1
        inside_drawing = drawing or is_drawing(element)
        for part in element.content:
            if isinstance(part, str):
                # The importer writes the text that an element generates after
                # its content when it reaches the element's end tag.
                if isinstance(part, Generated) and part.after:
                    events.append(("tag", element.end_at))
                if inside_drawing or not shows_text:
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
            # An empty item is a block of one line end. It begins at the last
            # tag before the item's end tag. For an empty-element tag (`<li/>`),
            # that is the tag itself, because the parser reports its end where
            # the tag ends.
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
        """Returns a picture's number in the book, which it finds by the file
        that `src` or `href` names, and its width and height from the book's
        styles or else from its attributes."""
        attributes = element.attributes
        if name_of(element) == "img":
            source = attributes.get("src", "")
        else:
            source = attributes.get("href")
            if source is None:
                source = next((value for name, value in attributes.items() if name.rpartition(":")[2] == "href"), "")
        path = resolved(self.base, source)
        number = self.pictures.get(path, NO_PICTURE) if path is not None else NO_PICTURE
        sizes = element.came["sizes"]
        width = sizes["width"] if "width" in sizes else attribute_length(attributes["width"]) \
            if "width" in attributes else NO_SIZE
        height = sizes["height"] if "height" in sizes else attribute_length(attributes["height"]) \
            if "height" in attributes else NO_SIZE
        return number, width, height

    def link_of(self, attributes: dict) -> tuple | None:
        """Returns a link's chapter, its fragment, its kind before the check for
        raised text, and whether the fragment was too long. Returns None for an
        `a` that is not a link."""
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
        backlink = any(":" in name and name.rpartition(":")[2] == "type" and "backlink" in words(value)
                       for name, value in attributes.items()) or "doc-backlink" in words(attributes.get("role", ""))
        path = self.path if href[0] in "#?" else resolved(self.base, href)
        if path is not None and path.startswith(b"/"):
            path = None  # No reference can resolve to such a name in the ZIP file.
        chapter = self.chapters.get(path) if path else None
        if chapter is None:
            return (0, b"", "outside", False)
        number, linear = chapter
        # The place is the text after the first '#', with each %XX of two
        # hexadecimal digits decoded to its byte.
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
        kind = "backlink" if backlink else "note" if note else "inside" if linear else "inferred-note"
        return (number, b"" if too_long else bytes(place), kind, too_long)

    def follow_link(self, event: tuple) -> bool:
        """Updates the open link for the start or the end of an `a`. A link
        opens only if none is open, and only its own element's end closes it.
        Returns True if this closed a link that was written."""
        if event[0] == "a":
            if self.link is None and event[2] is not None:
                self.link = {"element": event[1], "to": event[2], "begun": False}
                self.places_left_out += 1 if event[2][3] else 0
            return False
        if self.link is not None and self.link["element"] == event[1]:
            begun = self.link["begun"]
            self.link = None
            return begun
        return False

    def link_item(self, raised: bool) -> tuple:
        """Marks the open link as begun, and returns the item that begins it.
        `raised` is whether its text is raised."""
        chapter, place, kind, _ = self.link["to"]
        if raised and kind == "inside":
            kind = "inferred-note"
        self.link["begun"] = True
        self.links += 1
        self.links_to_notes += 1 if kind in ("note", "inferred-note") else 0
        self.links_outside += 1 if kind == "outside" else 0
        return ("link", kind, chapter, place)

    def gather(self) -> None:
        """Collects the contents of each block in the block's list: each
        character, with its element, whether its white space is as written, and
        the number of its run of text between two tags; line ends, from `br` and
        from white space that `pre-line` keeps; pictures; ids; links; and the
        end of the floated text that began the block."""
        block = None
        tag = 0
        before: list[str] = []   # White space as written since the last block or boundary.
        word = "outside"         # word_after() for the last character, for `capitalize`.
        waiting: list[bytes] = []  # Ids between blocks, which belong to the start of the next.
        links: list[tuple] = []  # Starts and ends of `a` between blocks, which come first in the next.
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
                # The next event is the one that began the block.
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
                continue  # A rule has no contents.
            elif what == "text":
                _, text, element = event
                text, word = in_case(text, element.came["text"].transform, word)
                white_space = element.came["lines"].white_space
                as_written = white_space == "as written"
                if block is not None:
                    block["things"] += [("line end",) if ch == "\n" and white_space == "line ends" else
                                        ("character", ch, as_written, element, number) for ch in text]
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
        """Returns the blocks that the importer writes for a block of the
        document, with the ids and the links of a last part that it does not
        write.

        A picture becomes a separate block if it is alone on a line of a
        paragraph or a heading that is not in a cell. Before it must be the
        block's start or a line end, and after it a line end, which the importer
        drops, or the block's end. The text before the picture becomes one
        block, which ends with its line end. The text after it becomes another,
        if there is any.
        """
        fact = block["fact"]
        things, tags = block["things"], block["tags"]
        if fact["kind"] not in ("paragraph", "heading") or fact["cell"] is not None:
            return [block], [], []
        made: list[dict] = []
        link = None if self.link is None else dict(self.link)
        start = 0
        source = block["source"]
        wrote = after_end = False  # Whether this part has written contents, and whether they end with a line end.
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
                pass  # The importer drops a line end that `pre-line` keeps before a block's first text.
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
                # A picture. The importer holds it if it is the first thing in a
                # part that may contain only this picture, or if it begins a
                # later line and no link is open.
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
                                    alone = False  # A second link ends the wait.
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
                        # The block before the picture also gets the ids between
                        # the picture and the line's end, because the importer
                        # has not ended that block when it reaches them.
                        late = [index for index in range(at + 1, end) if things[index][0] == "id"]
                        made.append(part(things[start:at] + [things[index] for index in late],
                                         tags[start:at] + [tags[index] for index in late], source))
                        rest = [index for index in range(at, end) if index not in late]
                        made.append(part([things[index] for index in rest], [tags[index] for index in rest],
                                         tags[at]))
                    else:
                        made.append(part(things[start:end], tags[start:end], source))
                    # A link ends with the block in which it began.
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
        # The part after the last picture has no text. Its ids belong to the
        # start of the next block that the importer writes, and a link that
        # opens there stays open in that block.
        return made, [thing[1] for thing in last if thing[0] == "id"], \
            [thing for thing in last if thing[0] in ("a", "/a")]


    def may_be_dropped(self, block: dict) -> bool:
        """Returns whether a block contains only a picture that may be the drop
        cap of the next paragraph. The block must be a paragraph in a floated
        block element, outside any cell, with no drop cap. The picture must be
        outside any link, and its `alt` must be one letter, with at most two
        quotation marks before it and any combining marks after it."""
        fact = block["fact"]
        if fact["kind"] != "paragraph" or not fact["floated"] or fact["cell"] is not None or \
                fact["holder"] is not None or fact["letter"] is not None:
            return False
        open_links: list[int] = []
        pictures = []
        as_written = list(block["before"])  # White space as written before the picture.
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
        return alt != "" and is_letter(alt[0]) and all(is_combining(ch) for ch in alt[1:])

    @staticmethod
    def takes_picture(block: dict) -> bool:
        """Returns whether a block takes the previous floated picture as its
        drop cap. It must be a paragraph that begins with text, is not floated,
        is not in a cell, and has no drop cap."""
        fact = block["fact"]
        return block["by_text"] and fact["kind"] == "paragraph" and not fact["floated"] and \
            fact["cell"] is None and fact["holder"] is None and fact["letter"] is None

    def run_of(self, text, size: int) -> tuple:
        """Returns the style of text as a style item records it. Its size is
        relative to the block's size, and its language is 0 if it is the book's
        own."""
        language = text.language
        if language and css.lower(self.styles.languages[language - 1]) == self.own:
            language = 0
        # A style item records that a property is the book's only if the
        # property is on.
        self.said_not += 1 if set(text.from_book) - set(text.bits) else 0
        return (sum(1 << BITS.index(bit) for bit in text.bits),
                sum(1 << BITS.index(bit) for bit in text.from_book if bit in text.bits),
                FAMILIES.index(text.family), text.family_from_book, language,
                min(65535, (text.size * 1000 + size // 2) // size) if size else 1000, text.letter_spacing)

    @staticmethod
    def held(blanks: list[str]) -> tuple[list[str], int]:
        """Returns the white space as written that the importer keeps before a
        block's first text, which is at most MOST_HELD characters after the last
        line end, and how many characters it drops."""
        if "\n" in blanks:
            blanks = blanks[len(blanks) - blanks[::-1].index("\n"):]
        return blanks[:MOST_HELD], max(0, len(blanks) - MOST_HELD)

    def write(self, block: dict) -> tuple[str, list[tuple], list[tuple]]:
        """Returns the importer's output for a block: its first line, its items,
        and its ids, each with its offset in the block. The offset counts the
        bytes of text, and one for each picture."""
        fact = block["fact"]
        size = fact["size"][0]
        things = block["things"]

        # The contents that can begin the block's text.
        solid = [at for at, thing in enumerate(things)
                 if thing[0] in ("picture", "br") or (thing[0] == "character" and thing[1] not in BLANK)]
        first = solid[0] if solid else len(things)
        kept, over = self.held(block["before"] + [thing[1] for thing in things[:first]
                                                  if thing[0] == "character" and thing[2]])

        # The importer's output, in order: ("text", its style, its bytes,
        # whether a link may begin with it, and for a character of the document,
        # the number of its run of text), ("picture", its `alt`, its number and
        # size), ("id", its name), ("float ends",), and the start and end of each
        # `a`.
        #
        # Collapsed white space becomes a space if its line has output before it
        # and after it. The importer writes that space together with the output
        # after it. A link never begins with such a space, with held white
        # space, or with a line end.
        out: list[tuple] = []
        space = None
        begun = False  # Whether this line has output.
        for at, thing in enumerate(things):
            what = thing[0]
            if what in ("id", "float ends", "a", "/a"):
                out.append(thing)
                continue
            if what == "line end" and at < first:
                continue  # The importer drops a line end that `pre-line` keeps before the block's first text.
            if what in ("br", "line end"):
                out.append(("text", None, b"\n", False))
                space, begun, kept, over = None, False, [], 0
                continue
            if at < first:
                # White space before the block's first text, of which held()
                # returned the part to keep. The importer also ignores a `wbr`
                # there.
                continue
            if what == "character" and thing[1] in BLANK and not thing[2]:
                if begun and space is None:
                    space = self.run_of(thing[3].came["text"], size)
                continue
            run = self.run_of(thing[1 if what == "wbr" else 2 if what == "picture" else 3].came["text"], size)
            if space is not None:
                out.append(("text", space, b" ", False))
                space = None
            # The importer writes the held white space with the next output, and
            # then counts the characters that it could not hold as left out.
            out += [("text", run, blank.encode(), False) for blank in kept]
            self.held_left_out += over
            kept, over = [], 0
            # A `wbr` becomes a zero width space, where a line may end.
            out.append(("picture", thing[1], thing[3]) if what == "picture" else
                       ("text", run, "\u200b".encode("utf-8"), True) if what == "wbr" else
                       ("text", run, thing[1].encode("utf-8"), True, thing[4]))
            begun = True
        # The style of each text before the first-letter rule applies. This
        # style decides whether a link refers to a note, whatever the final
        # style is.
        first_runs = [thing[1] if thing[0] == "text" else None for thing in out]

        # The first outputs decide whether the block begins with a drop cap.
        settled, dropped = 0, 0
        alone = False
        written = [at for at, thing in enumerate(out) if thing[0] != "id"]
        marks: list[int] = []
        # A link may begin inside the outputs that the importer holds while it
        # waits for the decision. After that link ends, the importer holds no
        # more text. Another link that opens also ends the wait, before that
        # link begins.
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
                        dropped = 1 if picture else len(marks) if letter and len(marks) <= MOST_DROPPED else 0
                        settled = at
                        break
                    continue
                fits = False
                if thing[0] == "text" and thing[1] is not None and not picture and not held_link_ended:
                    # The importer holds at most two quotation marks, a letter,
                    # and its combining marks. If a first-letter rule applies, a
                    # tag ends the marks.
                    ch = thing[2].decode("utf-8")
                    is_one = is_letter(ch) or (not floated and "0" <= ch <= "9")
                    belongs = is_combining(ch) and (floated or thing[4:] == out[marks[-1]][4:]) if letter else \
                        is_one or (ord(ch) in MARKS and len(marks) < 2)
                    if belongs and (not marks or out[marks[0]][1] == thing[1]) and \
                            sum(len(out[mark][2]) for mark in marks) + len(thing[2]) <= MOST_FIRST:
                        fits = True
                        marks.append(at)
                        letter = letter or is_one
                elif thing[0] == "picture" and floated and not marks and not picture and len(thing[1]) <= MOST_FIRST:
                    fits = picture = True
                if not fits:
                    settled = at
                    break
                if link is not None and not link["begun"]:
                    link["begun"] = held_link = True
            if letter and not floated:
                # The first letter and the marks before and after it get the style
                # of the first-letter rule.
                own, rule_floats = fact["letter"]
                run = self.run_of(own, size)
                for mark in marks:
                    out[mark] = ("text", run, *out[mark][2:])
                dropped = len(marks) if rule_floats and len(marks) <= MOST_DROPPED else 0
                settled = marks[-1] + 1
        elif fact["kind"] in ("paragraph", "heading") and "carried" not in block:
            # A paragraph or a heading that begins with a picture waits for the
            # next output. Without one, it becomes a picture block. Until then,
            # ids belong to the block's start.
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
        # The previous floated picture is the block's first character and its
        # drop cap.
        carried = block.get("carried")
        if carried is not None:
            dropped = 1
        self.dropped += 1 if dropped else 0

        # The items, and the offset of each id, which is the block's start until
        # the importer knows the block's first characters. A link begins before
        # the first picture or text in it that can begin a link, and before that
        # text's style item. It ends with its element, or with the block if that
        # ends first.
        items: list[tuple] = []
        ids: list[tuple] = [(0, name) for name in block["ids"]]
        into = 0
        run = PLAIN
        words = False  # Whether the block already has a character outside ORNAMENTS.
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
        """Returns a block's first line: its kind, a heading's level, its source
        offset, and the fields of its style.

        A block that is not the first of its element (`rest`) has no space
        above, page break, marker, or indent. It is kept with the previous block
        only if the book keeps the element together. A paragraph that takes the
        previous picture as its drop cap is at the picture's position, so it is
        kept with the block before the picture if the picture was.
        """
        fact = block["fact"]
        container = fact["container"]
        rest = block.get("rest", False)
        fields = []
        breaking = (1 if fact["breaks"] else 0) | (16 if fact["floated"] else 0) | (32 if fact["note"] else 0) | \
            (64 if fact["centred"] else 0) | (min(dropped, 3) << 8)
        if not rest and fact["note"] and (fact["note_start"] or block.get("picture_note_start")):
            breaking |= 4096
        with_previous, previous_from_book = block.get("picture_kept", fact["keep_before"])
        if rest:
            with_previous = fact["together"]
        breaking |= (2048 if with_previous else 0) | (4 if fact["together"] else 0)
        own = with_previous and not previous_from_book
        keep_from_book = False
        if container is not None:
            came = container.came
            lines = came["lines"]
            size, size_from_book = fact["size"]
            if lines.align != "unset" or lines.align_from_book:
                align = ALIGNS.index(lines.align) if lines.align != "unset" else 4
                fields.append(f"align={align}{star(lines.align_from_book)}")
            if lines.right_to_left:
                fields.append("direction=1")
            if size != 1000 or size_from_book:
                fields.append(f"size={size}{star(size_from_book)}")
            if lines.line_height is not None:
                how, much = lines.line_height
                fields.append("line=" + (f"{much},0,0,0" if how == "x" else "0," + numbers(much)) +
                              star(lines.line_height_from_book))
            elif lines.line_height_from_book:
                fields.append("line=0,0,0,0*")
            if lines.indent is not None and not rest:
                fields.append(f"indent={numbers(lines.indent)}{star(lines.indent_from_book)}")
            breaking |= (2 if came["keep"] else 0) | (8 if lines.spaces_as_written else 0)
            keep_from_book = came["keep_from_book"]
            # The bits count as the book's unless the element itself sets one of
            # them.
            own = own or (came["keep"] and not keep_from_book) or lines.spaces_as_written
            if fact["kind"] == "rule":
                # A rule that is a visible line. Without a border from the book,
                # the line is the `hr` element's own.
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
            marker, marker_from_book = fact["marker"]
            outer = "".join(f",{MARKERS.index(marker)},{number & 0xFFFFFFFF},{numbers(offset)}"
                            for marker, number, offset in fact["outer_markers"])
            fields.append(f"marker={MARKERS.index(marker)},{fact['number'] & 0xFFFFFFFF}{outer}"
                          f"{star(marker_from_book)}")
        if fact["cell"] is not None:
            table, row, column, rows, columns, header, depth = fact["cell"]
            fields.append(f"table={table},{row},{column},{rows},{columns},{1 if header else 0},{depth}")
        if fact["centred"]:
            fields.append(f"width={numbers(container.came['sizes']['width'])}*")
        # The distance in blocks back to the start of its row and of its table.
        # A block in a cell begins a table if the previous block is in no cell
        # or in another outermost table. It begins a row in those cases, and if
        # its outermost cell is in another row.
        number = self.headed
        self.headed += 1
        if fact["cell"] is not None:
            same_table = self.in_cell is not None and self.in_cell[0] == fact["outer"][0]
            if not same_table:
                self.table_first, self.first_row = number, 0
            if not same_table or self.in_cell[1] != fact["outer"][1]:
                self.row_first = number
            # Blocks after the table's first row also record how many columns
            # that row has in the outermost table.
            if self.row_first == self.table_first and fact["cell"][6] == 1:
                self.first_row = max(self.first_row, fact["cell"][2] + fact["cell"][4])
            columns = 0 if self.row_first == self.table_first else min(self.first_row, 255)
            fields.append(f"starts={min(number - self.row_first, 65535)},{min(number - self.table_first, 65535)},"
                          f"{columns}")
        self.in_cell = fact["outer"] if fact["cell"] is not None else None
        kind, level = ("picture", 0) if alone else (fact["kind"], fact["level"])
        return " ".join([f"block {kind} {level} {block['source']}"] + fields)

    def tell(self, block: dict, head: str, items: list[tuple], ids: list[tuple], named: list[int]) -> list[str]:
        """Returns a block as `bn-bundle chapter` prints it. Each id comes
        before the output at the same offset."""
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
