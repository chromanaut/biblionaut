#!/usr/bin/env python3
"""End-to-end test of how `bn-bundle import` divides a paragraph that is longer
than a block may be.

A block holds at most kSegmentMostBlockCharacters characters, and the importer
continues a longer paragraph in further blocks (docs/chapter-import.md,
"Paragraphs longer than a block"). This test imports a chapter with long
paragraphs of every kind that the rules cover, and reads the segment with
reference/segment.py.

The test then checks the blocks against the rules, which it applies to the text
of the document without any of the importer's code. The blocks must together
hold the paragraph's text. Each cut must be at the first place that the rules
allow. Every id must keep its place in the text, and all of a link's text must be
in a link in each block. Only a paragraph's first block may have the styles that
belong to its start.

usage: carry_tool.py BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import sys
import unicodedata
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from reference.segment import read_segment, record_of  # noqa: E402  (found through the path set just above)
from support import Failure, expect, run  # noqa: E402

REPOSITORY = Path(__file__).resolve().parent.parent.parent


def declared(header: str, name: str) -> int:
    """Returns the value of a constant that a header of the repository declares,
    so that the test uses the current limits."""
    match = re.search(r"\b" + name + r"\s*=\s*(\d+)\s*;", (REPOSITORY / header).read_text())
    expect(match is not None, f"{header} declares no {name}")
    return int(match.group(1))


MOST = declared("epub/include/epub/segment.h", "kSegmentMostBlockCharacters")
NEAR = declared("epub/include/epub/chapter_import.h", "kCarryNear")
SOON = declared("epub/include/epub/chapter_import.h", "kCarrySoon")
LATE = declared("epub/include/epub/chapter_import.h", "kCarryLate")
LAST = declared("epub/include/epub/chapter_import.h", "kCarryLast")
CARRIES_ON = 0x80  # The bit of `breaking` that marks a block as continuing the previous block.
PAGE_BEFORE, DROPPED, KEPT_WITH_PREVIOUS = 0x01, 0x300, 0x800

STOPS = ".!?…"
WIDE_STOPS = "。！？｡"
CLOSERS = "\"')]»’”›〉》」』）｣"
WORDS = ["lamp", "harbour", "quay", "evening", "went", "on", "with", "its", "and", "the", "nobody", "looked", "up",
         "café", "—", "well-known", "a", "it", "was", "lit", "before", "anyone", "asked"]
HAN = [chr(code) for code in range(0x4E00, 0x4E00 + 300)]
# Two scripts, each with its letters and combining marks. The marks of the first
# compose with none of its letters. The second is Thai, with vowel signs and tone
# marks.
MARKED = (["q", "x", "\u0410"], ["\u0323", "\u0301", "\u0489", "\u20D7"]), \
         ([chr(code) for code in range(0x0E01, 0x0E2F)], ["\u0E35", "\u0E38", "\u0E48", "\u0E49"])


# ---- The paragraphs, each as markup and as text ----

class Paragraph:
    """A paragraph of the document: its markup, the text that the markup
    produces, and the positions of its links and ids in that text. `written` is
    whether it keeps its white space as written, and `line_ends` whether it
    keeps only its line ends."""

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
        # An id after a space belongs before the space, which the importer has
        # not written yet.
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
    """Returns prose of at least `size` bytes, in sentences of various lengths.
    Some sentences end with a quotation mark after the stop. Without `stops`,
    the prose has no stop."""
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
    """Returns Chinese of at least `size` bytes, without spaces. Some sentences
    end with a quotation mark after the stop. Without `stops`, the text has no
    stop."""
    out = ""
    while len(out.encode()) < size:
        out += "".join(rng.choice(HAN) for _ in range(rng.randrange(4, 50)))
        if stops:
            out += rng.choice(WIDE_STOPS[:3]) + ("」" if rng.randrange(4) == 0 else "")
    return out


def marked(rng: random.Random, size: int, letters: list[str], marks: list[str]) -> str:
    """Returns text of at least `size` bytes, without spaces. Each letter has at
    most three combining marks after it, in canonical order."""
    out = ""
    while len(out.encode()) < size:
        out += unicodedata.normalize("NFC", rng.choice(letters) + "".join(rng.sample(marks, rng.randrange(4))))
    return out


def made_paragraphs(rng: random.Random) -> list[Paragraph]:
    paragraphs = [Paragraph().add("A short paragraph before them.")]
    paragraphs.append(Paragraph().add(sentences(rng, 4 * MOST)))
    paragraphs.append(Paragraph().add(sentences(rng, 3 * MOST, stops=False)))
    paragraphs.append(Paragraph().add(chinese(rng, 4 * MOST)))
    paragraphs.append(Paragraph().add(chinese(rng, 2 * MOST + 100, stops=False)))
    paragraphs += [Paragraph().add(marked(rng, 4 * MOST, *some)) for some in MARKED]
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
    # A link whose full stops are the first within kCarryNear of the limit, and
    # an id directly after the link.
    near = Paragraph().add(sentences(rng, MOST - NEAR - 200, stops=False) + " ")
    while len(near.text.encode()) + 7 < MOST - NEAR:
        near.add("x ")
    near.link("Linked. Text. On.").add(" ").mark("mark", "Marked.").add(" " + sentences(rng, 2 * MOST))
    paragraphs.append(near)
    # Two links, each of which covers every place where a cut is possible, so the
    # importer must cut inside the link. The first link has spaces. The second
    # has none, and needs more than two blocks.
    paragraphs.append(Paragraph().add(sentences(rng, MOST - NEAR - 300) + " ")
                      .link(sentences(rng, NEAR + 600, stops=False)).add(" " + sentences(rng, MOST)))
    paragraphs.append(Paragraph().add("Before it, ").link(marked(rng, 2 * MOST, *MARKED[0])).add(" and after it."))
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


# ---- The rules ----

def ends_sentence(before: bytes, wide: bool) -> bool:
    """Returns whether text ends with a stop and any closing marks after it. The
    stop is a period, a question mark, an exclamation mark, or an ellipsis, or
    with `wide`, a Chinese or Japanese stop."""
    text = before[-64:].decode("utf-8", "ignore").rstrip(CLOSERS)
    return text != "" and text[-1] in (WIDE_STOPS if wide else STOPS)


def places(text: bytes, written: bool, start: int, avoided) -> list[tuple[int, str]]:
    """Returns the places where the rules allow a cut in a block that begins
    `start` bytes into a paragraph's text. Each place is the number of bytes
    that the block would hold, and the kind of the place. `avoided(at)` returns
    whether that byte is inside a link or has an id, where the importer waits
    until the block is within kCarryLate of the limit."""
    found: list[tuple[int, str]] = []
    for at in range(start + 1, min(len(text), start + MOST + 1)):
        held = at - start
        after = text[at:at + 1]
        # Only a line end may fill the last byte of a full block, and a cut may
        # not divide a character.
        if (held == MOST and text[at - 1:at] != b"\n") or (after[0] & 0xC0) == 0x80:
            continue
        near, soon = (LATE, LATE) if avoided(at) else (NEAR, SOON)
        following = text[at:at + 4].decode("utf-8", "ignore")[:1]
        before = text[max(start, at - 64):at]
        if before.endswith(b"\n") and after != b"\n" and held + near >= MOST:
            found.append((held, "line end"))
        elif ends_sentence(before, True) and following not in CLOSERS and held + near >= MOST:
            found.append((held, "sentence"))
        elif not written and after == b" " and held + (near if ends_sentence(before, False) else soon) >= MOST:
            found.append((held, "sentence" if ends_sentence(before, False) else "space"))
        elif written and before.endswith(b" ") and held + soon >= MOST:
            found.append((held, "space"))
        elif following not in " \t\n" and unicodedata.category(following)[0] != "M" and held + LAST >= MOST:
            found.append((held, "between characters"))
    return found


def check_paragraph(number: int, paragraph: Paragraph, blocks: list[dict], first: int, ids: list[tuple],
                    counts: dict) -> None:
    what = f"paragraph {number}"
    text = paragraph.text.encode()
    starts = []  # The position of each block's text in the paragraph's text.
    at = 0
    for index, block in enumerate(blocks):
        here = f"{what}, block {first + index}"
        mine = b"".join(item[1] for item in block["items"] if item[0] == "text")
        mine.decode()  # Raises an exception if the block ends inside a character.
        # The importer reserves a block's last character for a line end.
        expect(block["characters"] <= (MOST if mine.endswith(b"\n") else MOST - 1),
               f"{here}: the block holds {block['characters']} characters, more than it may")
        expect(text[at:at + len(mine)] == mine, f"{here}: the block's text differs from the paragraph's from "
               f"byte {at}: {mine[:40]!r}, where the paragraph has {text[at:at + 40]!r}")
        starts.append(at)
        at += len(mine)
        if index + 1 < len(blocks):
            # The importer drops the space at a cut, unless the paragraph keeps
            # its white space as written.
            if not paragraph.written and text[at:at + 1] == b" ":
                at += 1
                expect(not mine.endswith(b" "), f"{here}: the block ends with a space")
    expect(at == len(text), f"{what}: the paragraph's blocks hold {at} of its {len(text)} bytes")

    def avoided(place: int) -> bool:
        return any(start < place < end for start, end in paragraph.links) or place in paragraph.ids.values()

    for index in range(len(blocks) - 1):
        here = f"{what}, the cut after block {first + index}"
        start, held = starts[index], blocks[index]["characters"]
        allowed = places(text, paragraph.written, start, avoided)
        expect(allowed != [], f"{here}: the rules allow no place for it")
        expect(held == allowed[0][0], f"{here}: the block holds {held} characters, and the first place the "
               f"rules allow is after {allowed[0][0]}, of the kind {allowed[0][1]}")
        counts[allowed[0][1]] = counts.get(allowed[0][1], 0) + 1

    for name, block, into in ids:
        if name.decode() in paragraph.ids and first <= block < first + len(blocks):
            index = block - first
            expect(starts[index] + into == paragraph.ids[name.decode()],
                   f"{what}: id {name!r} is {into} into block {block}, which is not where its element is")
            expect(into < blocks[index]["characters"], f"{what}: id {name!r} is at the end of block {block}")
            counts["ids"] = counts.get("ids", 0) + 1
    # In each block that has text of a link, that text must be a link.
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
        parts = [text[max(link_start, begins):min(link_end, begins + block["characters"])]
                 for begins, block in zip(starts, blocks)]
        parts = [part for part in parts if part]
        wanted += parts
        counts["links cut"] = counts.get("links cut", 0) + len(parts) - 1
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
        # The cell beside the long one is a separate paragraph.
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
