#!/usr/bin/env python3
"""End-to-end check of how `bn-bundle import` cuts a paragraph longer than a block may be, run by CTest.

A block has so many characters at the most (kSegmentMostBlockCharacters), and the importer carries a longer
paragraph on in blocks after it (docs/chapter-import.md, "A paragraph longer than a block may be"). This makes a
book whose chapter has paragraphs past the most, of every kind the rules speak of: prose with sentences, prose
with none, Chinese with no space, Chinese with no stop, text as written with line ends and without, lines ended
by `br`, a paragraph with a link and an id where it would be cut, one with a link longer than the room near the
most, and one in a cell of a table; and short paragraphs among them. It has `bn-bundle` make the bundle and
import the chapter, reads the segment with the reader of the format in segment_tool.py, and holds what it finds to
what the rules promise, from the document's own text and nothing of the importer's:

  - no block has more characters than a block may have, and none but one that ends with a line end has the
    last of them;
  - a paragraph is a block, and the blocks after it that say they carry it on, each one whose end said so; and
    their text, with the space a cut at a space leaves out put back, is the paragraph's;
  - a block that carries on another has none of what only a paragraph's first block has, and one in a cell is
    in that cell, its row beginning as far back as the blocks of the row do;
  - each cut is at the first place the rules allow: after a line end or a sentence's end once the block is
    within kCarryNear of the most, at a space once it is within kCarrySoon, and where there is none of those,
    between two characters, the block left with room for no more than a line end; a cut is never inside a
    character, and a place inside a link, or where an id was put since the last text, is none;
  - an id is where its element is in the paragraph's text, and not at a block's end; and a link's text is
    whole in one block, but where a cut had to fall inside it, when it ends with the block.

usage: carry_tool.py BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import segment_tool  # noqa: E402  (found through the path set just above)
from epub_tool import Failure, expect  # noqa: E402

REPOSITORY = Path(__file__).resolve().parent.parent.parent


def declared(header: str, name: str) -> int:
    """A number a header of the repository declares a constant to be: the rules as they stand."""
    match = re.search(r"\b" + name + r"\s*=\s*(\d+)\s*;", (REPOSITORY / header).read_text())
    expect(match is not None, f"{header} declares no {name}")
    return int(match.group(1))


MOST = declared("epub/include/epub/segment.h", "kSegmentMostBlockCharacters")
NEAR = declared("epub/include/epub/chapter_import.h", "kCarryNear")
SOON = declared("epub/include/epub/chapter_import.h", "kCarrySoon")
CARRIES_ON = 0x80  # The bit of a block's breaking that says it carries on the block before.
PAGE_BEFORE, DROPPED = 0x01, 0x300

STOPS = ".!?…"
WIDE_STOPS = "。！？｡"
CLOSERS = "\"')]»’”›〉》」』）｣"
WORDS = ["lamp", "harbour", "quay", "evening", "went", "on", "with", "its", "and", "the", "nobody", "looked", "up",
         "café", "—", "well-known", "a", "it", "was", "lit", "before", "anyone", "asked"]
HAN = [chr(code) for code in range(0x4E00, 0x4E00 + 300)]


# ---- The paragraphs, each as the document has it and as its text is ----

class Paragraph:
    """A paragraph the document has: what is written of it, the text that comes of that, where its links are in
    the text, where its ids are, and whether its white space is as written."""

    def __init__(self, written: bool = False, cell: bool = False) -> None:
        self.markup = ""
        self.text = ""
        self.links: list[tuple[int, int]] = []
        self.ids: dict[str, int] = {}
        self.written = written
        self.cell = cell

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
        # Before white space that has not yet become a space.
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
        return "<p>" + self.markup + "</p>"


def sentences(rng: random.Random, size: int, stops: bool = True) -> str:
    """Prose of so many bytes at the least: sentences of a few words to many, some ending in a mark that
    closes after the stop; or, without `stops`, words and never a stop."""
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
    """Chinese of so many bytes at the least, with no space: sentences ending in one of its stops, now and
    then with a quotation mark closing after it; or, without `stops`, characters and nothing else."""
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
    # A link whose full stops are the first in the room near the most, and an id after the next.
    near = Paragraph().add(sentences(rng, MOST - NEAR - 200, stops=False) + " ")
    while len(near.text.encode()) + 7 < MOST - NEAR:
        near.add("x ")
    near.link("Linked. Text. On.").add(" ").mark("mark", "Marked.").add(" " + sentences(rng, 2 * MOST))
    paragraphs.append(near)
    # A link that runs on past the room near the most: nothing else will do, and it ends with its block.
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


def run(*command: str) -> None:
    result = subprocess.run(command, capture_output=True, check=False)
    expect(result.returncode == 0, f"{command[1:3]} ended with {result.returncode}: {result.stderr[-300:]!r}")


# ---- What the rules promise ----

def ends_sentence(before: bytes, wide: bool) -> bool:
    """Whether text ends with a stop and what closes after it: a full stop, a question or an exclamation mark
    or an ellipsis, or, `wide`, one of Chinese and Japanese."""
    text = before[-64:].decode("utf-8", "ignore").rstrip(CLOSERS)
    return text != "" and text[-1] in (WIDE_STOPS if wide else STOPS)


def places(text: bytes, written: bool, start: int, excluded) -> list[tuple[int, str]]:
    """The places a block that begins `start` bytes into a paragraph's text may be cut at, by the rules: how many
    bytes of the paragraph it would then hold, and what kind of place each is. `excluded(at)` says of a place at
    that byte of the paragraph that a link is open there or an id was put there."""
    found: list[tuple[int, str]] = []
    for at in range(start + 1, min(len(text), start + MOST + 1)):
        held = at - start
        after = text[at:at + 1]
        # Only a line end may take a block's last character; and no place is inside a character.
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
        # A block leaves room for a line end after its text: only a line end takes its last character.
        expect(block["characters"] <= (MOST if mine.endswith(b"\n") else MOST - 1),
               f"{here}: {block['characters']} characters")
        expect(text[at:at + len(mine)] == mine, f"{here}: its text is not the paragraph's from {at}: "
               f"{mine[:40]!r}, where the paragraph has {text[at:at + 40]!r}")
        starts.append(at)
        at += len(mine)
        if index + 1 < len(blocks):
            # The space a cut at a space leaves out, but where white space is as written.
            if not paragraph.written and text[at:at + 1] == b" ":
                at += 1
                expect(not mine.endswith(b" "), f"{here}: it ends with a space")
    expect(at == len(text), f"{what}: its blocks hold {at} bytes of its {len(text)}")

    def excluded(place: int) -> bool:
        return any(start < place < end for start, end in paragraph.links) or place in paragraph.ids.values()

    for index in range(len(blocks) - 1):
        here = f"{what}, the cut after block {first + index}"
        start, held = starts[index], blocks[index]["characters"]
        allowed = places(text, paragraph.written, start, excluded)
        if allowed:
            expect(held == allowed[0][0], f"{here}: it holds {held} characters, and the first place the rules "
                   f"allow is after {allowed[0][0]}, at {allowed[0][1]}")
            counts[allowed[0][1]] = counts.get(allowed[0][1], 0) + 1
        else:
            # Between two characters: the next would not have fitted, a block leaving room only for a line end.
            following = text[start + held:].decode("utf-8")[:1]
            room = MOST if following == "\n" else MOST - 1
            expect(held + len(following.encode()) > room, f"{here}: cut between characters at {held}, where the "
                   f"next would have fitted and no place was")
            counts["between characters"] = counts.get("between characters", 0) + 1

    # Ids where their elements are, and none at a block's end.
    for name, block, into in ids:
        if name.decode() in paragraph.ids and first <= block < first + len(blocks):
            index = block - first
            expect(starts[index] + into == paragraph.ids[name.decode()],
                   f"{what}: id {name!r} is {into} into block {block}, which is not where its element is")
            expect(into < blocks[index]["characters"], f"{what}: id {name!r} is at the end of block {block}")
            counts["ids"] = counts.get("ids", 0) + 1
    # Each link whole in a block; where a cut fell inside it, as far as the cut, and no more of it a link.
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
    expect(links == wanted, f"{what}: its links are {[link[:30] for link in links]}, and the rules have "
           f"{[link[:30] for link in wanted]}")


def check_records(number: int, paragraph: Paragraph, blocks: list[dict]) -> None:
    what = f"paragraph {number}"
    first = blocks[0]["style"]
    for index, block in enumerate(blocks):
        style = block["style"]
        breaking = style["breaking"][0][0] if "breaking" in style else 0
        expect(bool(breaking & CARRIES_ON) == (index > 0), f"{what}, block {index}: whether it carries on another")
        expect(block["carried_on"] == (index + 1 < len(blocks)), f"{what}, block {index}: whether its end says the "
               f"next carries it on")
        if index == 0:
            continue
        expect(block["kind"] == blocks[0]["kind"], f"{what}, block {index}: of the kind {block['kind']}")
        expect("before" not in style and "marker" not in style and not breaking & (PAGE_BEFORE | DROPPED),
               f"{what}, block {index}: something only a paragraph's first block has: {style}")
        expect(style.get("indent") == ((0, 0, 0), False), f"{what}, block {index}: an indent of {style.get('indent')}")
        if paragraph.cell:
            expect(style["table"] == first["table"], f"{what}, block {index}: in another cell, {style['table']}")
            expect(style["starts"][0][:2] == (first["starts"][0][0] + index, first["starts"][0][1] + index),
                   f"{what}, block {index}: its row and table begin {style['starts']} back")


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
        run(tool, "make", str(book), str(bundle))
        run(tool, "import", str(book), str(bundle), "0")
        data = bundle.read_bytes()
        chapter = segment_tool.read_segment(data, segment_tool.record_of(data, 0))
        blocks = chapter["blocks"]
        # The cell beside the one cut is a paragraph of its own.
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
        expect(at == len(blocks), f"the chapter has {len(blocks) - at} blocks more than the paragraphs")
        for kind in ("sentence", "space", "line end", "between characters", "ids", "links cut"):
            expect(counts.get(kind, 0) > 0, f"no cut, or nothing, of the kind {kind!r}: {counts}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-bundle import cuts {len(expected)} paragraphs as the rules have it: "
          + ", ".join(f"{count} {kind}" for kind, count in sorted(counts.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
