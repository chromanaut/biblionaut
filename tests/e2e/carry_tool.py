#!/usr/bin/env python3
"""End-to-end check of how `bn-bundle import` cuts a paragraph longer than a block may be, run by CTest.

A block holds at most a fixed number of characters (kSegmentMostBlockCharacters), and the importer continues a
longer paragraph in the blocks after it (docs/chapter-import.md, "Paragraphs longer than a block"). This test makes
a book whose chapter has paragraphs longer than that limit, of every kind that the rules cover: prose with
sentences, prose with none, Chinese with no space, Chinese with no stop, text whose white space is as written with
line ends and without, lines ended by `br`, lines ended by line feeds that `white-space: pre-line` keeps, a
paragraph with a link and an id where it would be cut, one with a link longer than the stretch within kCarryNear of
the limit, and one in a table cell; and short paragraphs among them. It
has `bn-bundle` make the bundle and import the chapter, reads the segment with reference/segment.py's reading of the
format, and checks what it finds against what the rules promise, using the document's own text and none of the
importer's code:

  - no block has more characters than the limit, and only a block that ends with a line end reaches the limit;
  - a paragraph is a block followed by the blocks marked as continuing it, each after a block whose end recorded
    that; and their text, with the space that a cut at a space drops put back, is the paragraph's text;
  - a block that continues another has none of what only a paragraph's first block has, and one in a cell is in that
    cell, with its row beginning as far back as the row's other blocks do;
  - each cut is at the first place that the rules allow: after a line end or the end of a sentence once the block is
    within kCarryNear of the limit, at a space once it is within kCarrySoon, and where there is none of those,
    between two characters, leaving the block room for no more than a line end; a cut is never inside a character,
    and a position inside a link, or where an id was placed since the last text, is not a place to cut;
  - an id is where its element is in the paragraph's text, and not at a block's end; and a link's text is whole in
    one block, except where a cut had to fall inside the link, and then the link ends with the block.

usage: carry_tool.py BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import sys
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from reference.segment import read_segment, record_of  # noqa: E402  (found through the path set just above)
from support import Failure, expect, run  # noqa: E402

REPOSITORY = Path(__file__).resolve().parent.parent.parent


def declared(header: str, name: str) -> int:
    """The value that a header of the repository declares for a constant: the rules as they stand."""
    match = re.search(r"\b" + name + r"\s*=\s*(\d+)\s*;", (REPOSITORY / header).read_text())
    expect(match is not None, f"{header} declares no {name}")
    return int(match.group(1))


MOST = declared("epub/include/epub/segment.h", "kSegmentMostBlockCharacters")
NEAR = declared("epub/include/epub/chapter_import.h", "kCarryNear")
SOON = declared("epub/include/epub/chapter_import.h", "kCarrySoon")
CARRIES_ON = 0x80  # The breaking bit that marks a block as continuing the block before it.
PAGE_BEFORE, DROPPED, KEPT_WITH_PREVIOUS = 0x01, 0x300, 0x800

STOPS = ".!?…"
WIDE_STOPS = "。！？｡"
CLOSERS = "\"')]»’”›〉》」』）｣"
WORDS = ["lamp", "harbour", "quay", "evening", "went", "on", "with", "its", "and", "the", "nobody", "looked", "up",
         "café", "—", "well-known", "a", "it", "was", "lit", "before", "anyone", "asked"]
HAN = [chr(code) for code in range(0x4E00, 0x4E00 + 300)]


# ---- The paragraphs, each as markup in the document and as text ----

class Paragraph:
    """A paragraph of the document: its markup, the text that the markup produces, where its links and its ids are
    in the text, whether its white space is as written, and whether only its line ends are."""

    def __init__(self, written: bool = False, cell: bool = False, line_ends: bool = False) -> None:
        self.markup = ""
        self.text = ""
        self.links: list[tuple[int, int]] = []
        self.ids: dict[str, int] = {}
        self.written = written
        self.cell = cell
        self.line_ends = line_ends

    def add(self, text: str) -> Paragraph:
        self.markup += escape(text)
        self.text += text
        return self

    def link(self, text: str) -> Paragraph:
        start = len(self.text.encode())
        self.add_markup("<a href='https://example.org/'>", text, "</a>")
        self.links.append((start, len(self.text.encode())))
        return self

    def mark(self, name: str, text: str) -> Paragraph:
        # Before white space that has not yet been collapsed to a space.
        self.ids[name] = len(self.text.encode()) - (1 if not self.written and self.text.endswith(" ") else 0)
        self.add_markup(f"<span id='{name}'>", text, "</span>")
        return self

    def line_end(self) -> Paragraph:
        self.markup += "<br/>"
        self.text += "\n"
        return self

    def add_markup(self, opening: str, text: str, closing: str) -> None:
        self.markup += opening + escape(text) + closing
        self.text += text

    def html(self) -> str:
        if self.written:
            return "<pre>" + self.markup + "</pre>"
        if self.cell:
            return "<table><tr><td>" + self.markup + "</td><td>Beside.</td></tr></table>"
        if self.line_ends:
            return "<p style='white-space: pre-line'>" + self.markup + "</p>"
        return "<p>" + self.markup + "</p>"


def sentences(rng: random.Random, size: int, stops: bool = True) -> str:
    """Prose of at least `size` bytes: sentences of a few words to many, some with a closing quotation mark after
    the stop; or, without `stops`, words and no stop at all."""
    out: list[str] = []
    length = 0
    while length < size:
        words = [rng.choice(WORDS) for _ in range(rng.randrange(3, 60))]
        sentence = " ".join(words)
        if stops:
            sentence = sentence[0].upper() + sentence[1:] + rng.choice(STOPS)
            sentence = "“" + sentence + "”" if rng.randrange(6) == 0 else sentence
        out.append(sentence)
        length += len(sentence.encode()) + 1
    return " ".join(out)


def chinese(rng: random.Random, size: int, stops: bool = True) -> str:
    """Chinese of at least `size` bytes, with no space: sentences ending in one of its stops, sometimes followed by
    a closing quotation mark; or, without `stops`, characters and nothing else."""
    out = ""
    while len(out.encode()) < size:
        out += "".join(rng.choice(HAN) for _ in range(rng.randrange(4, 50)))
        if stops:
            out += rng.choice(WIDE_STOPS[:3]) + ("」" if rng.randrange(4) == 0 else "")
    return out


def made_paragraphs(rng: random.Random) -> list[Paragraph]:
    paragraphs = [Paragraph().add("A short paragraph before them.")]
    paragraphs.append(Paragraph().add(sentences(rng, 4 * MOST)))
    paragraphs.append(Paragraph().add(sentences(rng, 3 * MOST, stops=False)))
    paragraphs.append(Paragraph().add(chinese(rng, 4 * MOST)))
    paragraphs.append(Paragraph().add(chinese(rng, 2 * MOST + 100, stops=False)))
    lines = Paragraph(written=True)
    while len(lines.text.encode()) < 3 * MOST:
        lines.add(" ".join(rng.choice(WORDS) for _ in range(rng.randrange(1, 15))) + "\n")
    paragraphs.append(lines)
    paragraphs.append(Paragraph(written=True).add(sentences(rng, 2 * MOST, stops=False)))
    verse = Paragraph()
    for line in range(900):
        if line:
            verse.line_end()
        verse.add(" ".join(rng.choice(WORDS) for _ in range(rng.randrange(1, 8))))
    paragraphs.append(verse)
    kept = Paragraph(line_ends=True)
    for line in range(900):
        kept.add(("\n" if line else "") + " ".join(rng.choice(WORDS) for _ in range(rng.randrange(1, 8))))
    paragraphs.append(kept)
    # A link whose full stops are the first within kCarryNear of the limit, and an id after the next one.
    near = Paragraph().add(sentences(rng, MOST - NEAR - 200, stops=False) + " ")
    while len(near.text.encode()) + 7 < MOST - NEAR:
        near.add("x ")
    near.link("Linked. Text. On.").add(" ").mark("mark", "Marked.").add(" " + sentences(rng, 2 * MOST))
    paragraphs.append(near)
    # A link that extends past the stretch within kCarryNear of the limit: no other place will do, so the cut falls
    # inside it and the link ends with its block.
    paragraphs.append(Paragraph().add(sentences(rng, MOST - NEAR - 300) + " ")
                      .link(sentences(rng, NEAR + 600, stops=False)).add(" " + sentences(rng, MOST)))
    paragraphs.append(Paragraph(cell=True).add(sentences(rng, 3 * MOST)))
    paragraphs.append(Paragraph().add("And one after them."))
    return paragraphs


# ---- The book, made and imported ----

def write_book(path: Path, paragraphs: list[Paragraph]) -> None:
    document = ("<?xml version='1.0' encoding='utf-8'?>\n<html xmlns='http://www.w3.org/1999/xhtml'><head><title>T"
                "</title></head><body>" + "\n".join(paragraph.html() for paragraph in paragraphs) + "</body></html>")
    package = ("<?xml version='1.0'?><package xmlns='http://www.idpf.org/2007/opf' version='3.0' "
               "unique-identifier='id'><metadata xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:identifier "
               "id='id'>carry</dc:identifier><dc:title>Long paragraphs</dc:title><dc:language>en</dc:language>"
               "</metadata><manifest><item id='c' href='text/chapter.xhtml' media-type='application/xhtml+xml'/>"
               "</manifest><spine><itemref idref='c'/></spine></package>")
    container = ("<?xml version='1.0'?><container version='1.0' xmlns='urn:oasis:names:tc:opendocument:xmlns:"
                 "container'><rootfiles><rootfile full-path='content.opf' media-type='application/oebps-package+xml'"
                 "/></rootfiles></container>")
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr("mimetype", "application/epub+zip")
        archive.writestr("META-INF/container.xml", container, zipfile.ZIP_DEFLATED)
        archive.writestr("content.opf", package, zipfile.ZIP_DEFLATED)
        archive.writestr("text/chapter.xhtml", document, zipfile.ZIP_DEFLATED)


def run_bundle(*command: object) -> None:
    result = run(*command)
    expect(result.returncode == 0, f"{command[1:3]} exited with {result.returncode}: {result.stderr[-300:]!r}")


# ---- What the rules promise ----

def ends_sentence(before: bytes, wide: bool) -> bool:
    """Whether text ends with a stop and any closing marks after it: a full stop, a question mark, an exclamation
    mark or an ellipsis, or, with `wide`, a Chinese or Japanese stop."""
    text = before[-64:].decode("utf-8", "ignore").rstrip(CLOSERS)
    return text != "" and text[-1] in (WIDE_STOPS if wide else STOPS)


def places(text: bytes, written: bool, start: int, excluded) -> list[tuple[int, str]]:
    """The places where the rules allow a block that begins `start` bytes into a paragraph's text to be cut: how
    many bytes of the paragraph the block would then hold, and the kind of each place. `excluded(at)` returns
    whether a link is open at that byte of the paragraph or an id was placed there."""
    found: list[tuple[int, str]] = []
    for at in range(start + 1, min(len(text), start + MOST + 1)):
        held = at - start
        after = text[at:at + 1]
        # Only a line end may occupy a block's last character, and no place is inside a character.
        if excluded(at) or (held == MOST and text[at - 1:at] != b"\n") or (after[0] & 0xC0) == 0x80:
            continue
        before = text[max(start, at - 64):at]
        if before.endswith(b"\n") and after != b"\n" and held + NEAR >= MOST:
            found.append((held, "line end"))
        elif ends_sentence(before, True) and text[at:at + 4].decode("utf-8", "ignore")[:1] not in CLOSERS and \
                held + NEAR >= MOST:
            found.append((held, "sentence"))
        elif not written and after == b" " and held + (NEAR if ends_sentence(before, False) else SOON) >= MOST:
            found.append((held, "sentence" if ends_sentence(before, False) else "space"))
        elif written and before.endswith(b" ") and held + SOON >= MOST:
            found.append((held, "space"))
    return found


def check_paragraph(number: int, paragraph: Paragraph, blocks: list[dict], first: int, ids: list[tuple],
                    counts: dict) -> None:
    what = f"paragraph {number}"
    text = paragraph.text.encode()
    starts = []  # Where each block's text begins in the paragraph's.
    at = 0
    for index, block in enumerate(blocks):
        here = f"{what}, block {first + index}"
        mine = b"".join(item[1] for item in block["items"] if item[0] == "text")
        mine.decode()  # Whole characters, or this raises.
        # A block leaves room for a line end after its text: only a line end occupies its last character.
        expect(block["characters"] <= (MOST if mine.endswith(b"\n") else MOST - 1),
               f"{here}: the block holds {block['characters']} characters, more than it may")
        expect(text[at:at + len(mine)] == mine, f"{here}: the block's text differs from the paragraph's from "
               f"byte {at}: {mine[:40]!r}, where the paragraph has {text[at:at + 40]!r}")
        starts.append(at)
        at += len(mine)
        if index + 1 < len(blocks):
            # The space that a cut at a space drops, except where white space is as written.
            if not paragraph.written and text[at:at + 1] == b" ":
                at += 1
                expect(not mine.endswith(b" "), f"{here}: the block ends with a space")
    expect(at == len(text), f"{what}: the paragraph's blocks hold {at} of its {len(text)} bytes")

    def excluded(place: int) -> bool:
        return any(start < place < end for start, end in paragraph.links) or place in paragraph.ids.values()

    for index in range(len(blocks) - 1):
        here = f"{what}, the cut after block {first + index}"
        start, held = starts[index], blocks[index]["characters"]
        allowed = places(text, paragraph.written, start, excluded)
        if allowed:
            expect(held == allowed[0][0], f"{here}: the block holds {held} characters, and the first place the "
                   f"rules allow is after {allowed[0][0]}, of the kind {allowed[0][1]}")
            counts[allowed[0][1]] = counts.get(allowed[0][1], 0) + 1
        else:
            # Between two characters: the next character would not have fitted, because a block keeps its last
            # character for a line end.
            following = text[start + held:].decode("utf-8")[:1]
            room = MOST if following == "\n" else MOST - 1
            expect(held + len(following.encode()) > room, f"{here}: the importer cuts between characters at {held}, "
                   f"where the next character would have fitted and the rules allow no place")
            counts["between characters"] = counts.get("between characters", 0) + 1

    # Ids where their elements are, and none at a block's end.
    for name, block, into in ids:
        if name.decode() in paragraph.ids and first <= block < first + len(blocks):
            index = block - first
            expect(starts[index] + into == paragraph.ids[name.decode()],
                   f"{what}: id {name!r} is {into} into block {block}, which is not where its element is")
            expect(into < blocks[index]["characters"], f"{what}: id {name!r} is at the end of block {block}")
            counts["ids"] = counts.get("ids", 0) + 1
    # Each link is whole in one block; where a cut fell inside a link, the link runs as far as the cut, and none of
    # the rest is a link.
    links = []
    for block in blocks:
        inside = None
        for item in block["items"]:
            if item[0] == "link":
                inside = b""
            elif item[0] == "endlink":
                links.append(inside)
                inside = None
            elif item[0] == "text" and inside is not None:
                inside += item[1]
    wanted = []
    for link_start, link_end in paragraph.links:
        cuts = [starts[index] + blocks[index]["characters"] for index in range(len(blocks) - 1)]
        inner = [cut for cut in cuts if link_start < cut < link_end]
        wanted.append(text[link_start:inner[0] if inner else link_end])
        counts["links cut"] = counts.get("links cut", 0) + (1 if inner else 0)
    expect(links == wanted, f"{what}: the paragraph's links are {[link[:30] for link in links]}, and the rules "
           f"expect {[link[:30] for link in wanted]}")


def check_records(number: int, paragraph: Paragraph, blocks: list[dict]) -> None:
    what = f"paragraph {number}"
    first = blocks[0]["style"]
    for index, block in enumerate(blocks):
        style = block["style"]
        breaking = style["breaking"][0][0] if "breaking" in style else 0
        expect(bool(breaking & CARRIES_ON) == (index > 0), f"{what}, block {index}: the importer marks wrongly "
               "whether the block continues another")
        expect(block["carried_on"] == (index + 1 < len(blocks)), f"{what}, block {index}: the block's end records "
               f"wrongly whether the next block continues it")
        if index == 0:
            continue
        expect(block["kind"] == blocks[0]["kind"], f"{what}, block {index}: the block is of another kind, "
               f"{block['kind']}")
        expect("before" not in style and "marker" not in style and not breaking & (PAGE_BEFORE | DROPPED | KEPT_WITH_PREVIOUS),
               f"{what}, block {index}: the block has a style that only a paragraph's first block has: {style}")
        expect(style.get("indent") == ((0, 0, 0), False), f"{what}, block {index}: the block has an indent of "
               f"{style.get('indent')}")
        if paragraph.cell:
            expect(style["table"] == first["table"], f"{what}, block {index}: the block is in another cell, "
                   f"{style['table']}")
            expect(style["starts"][0][:2] == (first["starts"][0][0] + index, first["starts"][0][1] + index),
                   f"{what}, block {index}: the block's row and table begin {style['starts']} back")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        paragraphs = made_paragraphs(random.Random(20261202))
        book = work / "book.epub"
        write_book(book, paragraphs)
        bundle = work / "book.bundle"
        run_bundle(tool, "make", book, bundle)
        run_bundle(tool, "import", book, bundle, "0")
        data = bundle.read_bytes()
        chapter = read_segment(data, record_of(data, 0))
        blocks = chapter["blocks"]
        # The cell beside the cell that is cut is a separate paragraph.
        expected = [paragraph for given in paragraphs
                    for paragraph in ([given, Paragraph().add("Beside.")] if given.cell else [given])]
        counts: dict = {}
        at = 0
        for number, paragraph in enumerate(expected):
            expect(at < len(blocks), f"paragraph {number}: the chapter has no block for it")
            end = at + 1
            while end < len(blocks) and "breaking" in blocks[end]["style"] and \
                    blocks[end]["style"]["breaking"][0][0] & CARRIES_ON:
                end += 1
            check_records(number, paragraph, blocks[at:end])
            check_paragraph(number, paragraph, blocks[at:end], at, chapter["ids"], counts)
            counts["blocks carried on"] = counts.get("blocks carried on", 0) + end - at - 1
            at = end
        expect(at == len(blocks), f"the chapter has {len(blocks) - at} more blocks than the paragraphs need")
        for kind in ("sentence", "space", "line end", "between characters", "ids", "links cut"):
            expect(counts.get(kind, 0) > 0, f"the chapter has no case of the kind {kind!r}: {counts}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-bundle import cuts {len(expected)} paragraphs as the rules require: "
          + ", ".join(f"{count} {kind}" for kind, count in sorted(counts.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
