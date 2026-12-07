#!/usr/bin/env python3
"""End-to-end check of the book viewer in the desktop application, run by CTest.

`bn-font` makes a fonts image of a real font, Courier Prime, which the
build downloads: its regular as the serif and its bold as the serif's bold,
at two sizes. `bn-bundle` makes the bundle of a book and writes into it two
chapters described here, with a document between them that has nothing in
it, and every other document as nothing too, so that no chapter is left
for the viewer to import, its EPUB being on no card here:
a heading in bold that stands in the middle, paragraphs with margins and an
indent, one spread to both sides, enough for several pages. The desktop
application is run with BN_BOOK naming the image and BN_BOOK_JUSTIFY as
book, so that lines are justified as the book says, over a folder standing
for the card with the bundle in its pages folder, and the buttons are
pressed: Down through the first chapter into the second and once more,
where there is nothing; Up; Right; Left; Down. The simulated X4 saves a
picture of its panel at each refresh. A second run goes through the menu.

What is held to:

  - the pages the viewer says it showed going down are the pages `bn-pages`
    gives for the same bundle in the same image: each begins where the one
    before it ended, there, and has as many lines. `bn-pages` is the pager
    over the same setting, so this holds the viewer to having driven them
    as the tool does, on a page of the same size; what a block's record
    comes to is checked against a second working-out elsewhere;
  - what is on the panel is the text of the page: the ink of each picture,
    added up, is the ink of every character `bn-pages` prints for the
    page's lines, in the regular or the bold as its block is, and of a
    hyphen for each line that ends with one, which `bn-font info` gives
    for each glyph; and the viewer says it placed as many glyphs;
  - a page's two pictures agree, and the ink keeps to the page's margins,
    the 8 pixels the application leaves round the text;
  - the heading stands in the middle of the page, and the lines of the
    paragraph spread to both sides reach the right margin but the last;
  - Down at the book's end shows nothing new, and says so; Up from the
    second chapter's first page shows the first chapter's last, as
    `bn-pages back ... end` has it; Right and Left go to the starts of
    chapters, over the document that has nothing in it;
  - in the menu, from where the book was left: the other size chosen sets
    the page about where the page shown began, as `bn-pages page` has it,
    and the book chosen opens it again where it was left, which is that
    page; each list is said as it is shown, and the menu as it is closed;
  - where the book was left is saved: the next run, with no button
    pressed, opens it there, in the first size; and after Down twice and
    Power at once, the run woken from sleep opens it at the page last
    shown before the sleep;
  - with BN_BOOK_TOUR it goes through pages by itself and says when it is
    done; and an image that cannot be read is said, and so is a
    BN_BOOK_MARGIN that is no number;
  - a book made and imported by `bn-bundle` from an EPUB written here, of a
    picture standing by itself in the middle of its page, a PNG of the
    panel's four grays also written here, has its picture shown from the
    EPUB beside the bundle: its own size, at the page's top margin and in
    the middle across, with the margin BN_BOOK_MARGIN gives, each pixel the
    level it was and nothing else on the page, and the viewer says it made
    it; and the next run shows it the same from the cache, and says so;
  - and with that EPUB alone on a card, the viewer makes its bundle and
    imports its chapter, freeing its memory for each as on an X4, which
    has no PSRAM, logs that, and shows the picture the same, pixel for pixel; and the next run opens the bundle it made, makes nothing again,
    and shows the picture from the cache.

The presses are timed by the clock, not by the application's turns, and a
run that has not shown everything in time is run again with more.

usage: book_viewer.py APP BN_BUNDLE BN_PAGES BN_FONT BN_TRACE FONT_DIR TABLE WORK_DIR
"""

from __future__ import annotations

import os
import re
import shutil
import struct
import sys
import zipfile
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import epub_tool  # noqa: E402
import pages_tool  # noqa: E402
import segment_tool  # noqa: E402
import text_viewer  # noqa: E402
from text_viewer import Failure, expect, page_of, read_png, run  # noqa: E402

SIZES = (22, 30)
MARGIN = 8  # What the application leaves round the text, BN_BOOK_MARGIN not being set.
PAGE_WIDTH, PAGE_HEIGHT = text_viewer.PAGE_WIDTH, text_viewer.PAGE_HEIGHT
TEXT_WIDTH, TEXT_HEIGHT = PAGE_WIDTH - 2 * MARGIN, PAGE_HEIGHT - 2 * MARGIN
PICTURE_MARGIN = 20  # What BN_BOOK_MARGIN asks for, for the page with a picture.
PAGE = re.compile(r"^book: chapter (\d+) at (\d+)\+(\d+), (\d+) lines?, (\d+) glyphs?: ")
BOLD = 1
CENTRE, JUSTIFIED = 2, 3

WORDS = ("a able about after again all and any are as at be been before but by can come could day did do down "
         "each even every find first for from get give go good great had has have he her here him his how if in "
         "into is it its just know like little long look made make man many may me more most much must my new "
         "no not now of on one only or other our out over people said see she so some than that the their them "
         "then there these they thing think this time to two up use very was water way we well went were what "
         "when which who will with word work would write year you your reading remembering understanding "
         "considerable conversation").split()


def words(usable: list[str], seed: int, count: int) -> bytes:
    """Words of the list, taken in an order that depends on nothing but the seed."""
    out = []
    for at in range(count):
        seed = (seed * 1103515245 + 12345) % (1 << 31)
        out.append(usable[(seed >> 8) % len(usable)])
    return " ".join(out).encode()


def first_chapter(usable: list[str]) -> dict:
    """A heading in bold in the middle; a paragraph as it comes; one with a margin and an indent; one spread to
    both sides; and more, to several pages."""
    things: list[tuple] = []
    things += [("block", 2, 2, 10, {"align": ((CENTRE,), True)}), ("style", BOLD, 0, 0, False, 0, 1000),
               ("text", b"The first chapter"), ("end",)]
    things += pages_tool.plain(1, 20, words(usable, 1, 16))
    things += pages_tool.plain(1, 30, words(usable, 2, 16), {"left": ((64, 0, 0), True),
                                                            "indent": ((64, 0, 0), True)})
    things += pages_tool.plain(1, 40, words(usable, 3, 90), {"align": ((JUSTIFIED,), True)})
    for number in range(8):
        things += pages_tool.plain(1, 50 + 10 * number, words(usable, 10 + number, 70))
    return {"state": "whole", "reason": 0, "source_bytes": 500, "languages": [], "sizes": {}, "things": things}


def last_chapter() -> dict:
    things = pages_tool.plain(1, 10, b"The last chapter is one line.")
    return {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {}, "things": things}


def log_lines(bn_trace: str, capture: Path) -> list[str]:
    done = run([bn_trace, capture])
    return [line.split(" log  ", 1)[1] for line in done.stdout.decode("utf-8", "replace").splitlines()
            if " log  book: " in line]


def pages_said(lines: list[str]) -> list[dict]:
    """Each page the viewer says it showed, and whether with its grays: what the panel took is said on the line
    after the page's own."""
    said = []
    for at, line in enumerate(lines):
        if match := PAGE.match(line):
            chapter, block, into, count, glyphs = (int(number) for number in match.groups())
            panel = lines[at + 1] if at + 1 < len(lines) and lines[at + 1].startswith("book: the panel: ") else ""
            said.append({"chapter": chapter - 1, "from": f"{block}+{into}", "lines": count, "glyphs": glyphs,
                         "grays": "gray pass" in panel, "line": line})
    return said


def ink_of(page: dict, faces: dict, bold_blocks: set, size: int) -> tuple[int, int]:
    """The ink of a page as bn-pages prints it, and how many glyphs it is."""
    ink = glyphs = 0
    for line in page["text"]:
        face = faces[("serif", "bold" if line["block"] in bold_blocks else "regular", size)]
        for character in line["text"].decode() + ("-" if line["hyphen"] else ""):
            if character in " \t\r":
                continue
            expect(character in face, f"the face has no {character!r}")
            ink += face[character]["ink"]
            glyphs += 1 if face[character]["ink"] > 0 else 0
    return ink, glyphs


def glyph_faces(bn_font: str, image: Path, characters: str) -> dict:
    """For each face of the image, by kind, style and size, what `bn-font info` says of each character."""
    asked = [f"U+{ord(character):04X}" for character in sorted(set(characters))]
    done = run([bn_font, "info", image, "--glyphs", *asked])
    expect(done.returncode == 0, f"bn-font info ended with {done.returncode}: {done.stderr!r}")
    faces: dict = {}
    face = None
    for line in done.stdout.decode("utf-8").splitlines():
        if heading := re.match(r"^(\S+) +(\S+) +(\d+) px:", line):
            face = faces.setdefault((heading.group(1), heading.group(2), int(heading.group(3))), {})
        elif glyph := re.match(r"^  U\+([0-9A-F]+): glyph \d+, advance (\d+), (\d+) by (\d+) at (-?\d+), (-?\d+), "
                               r"ink (\d+),", line):
            advance, width, _, left, _, ink = (int(number) for number in glyph.groups()[1:])
            face[chr(int(glyph.group(1), 16))] = {"advance": advance, "width": width, "left": left, "ink": ink}
    return faces


# ---- A picture ----

PICTURE_WIDTH, PICTURE_HEIGHT = 60, 40
PICTURE_GRAYS = (0, 85, 170, 255)  # The panel's four levels, as grays.


def picture_level(x: int, y: int) -> int:
    """The level of the test picture's pixel: one of the four, so that made its own size in four levels it comes out
    as it is."""
    return (x + 2 * y) % 4


def levels_png() -> bytes:
    """An 8-bit gray PNG of those levels, written here."""
    def chunk(name: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))

    rows = b"".join(b"\x00" + bytes(PICTURE_GRAYS[picture_level(x, y)] for x in range(PICTURE_WIDTH))
                    for y in range(PICTURE_HEIGHT))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", PICTURE_WIDTH, PICTURE_HEIGHT, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def picture_book(path: Path) -> None:
    """A book of one document: the picture by itself, in a block that stands in the middle."""
    container = ('<?xml version="1.0"?><container version="1.0" '
                 'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
                 '<rootfile full-path="OEBPS/book.opf" media-type="application/oebps-package+xml"/>'
                 '</rootfiles></container>')
    package = ('<?xml version="1.0" encoding="UTF-8"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" '
               'unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
               '<dc:identifier id="id">a-picture</dc:identifier><dc:title>A picture</dc:title>'
               '<dc:language>en</dc:language></metadata><manifest>'
               '<item id="d" href="one.xhtml" media-type="application/xhtml+xml"/>'
               '<item id="p" href="levels.png" media-type="image/png"/></manifest>'
               '<spine><itemref idref="d"/></spine></package>')
    document = ('<?xml version="1.0" encoding="UTF-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head>'
                '<title>t</title></head><body><div style="text-align: center"><img src="levels.png" alt=""/></div>'
                '</body></html>')
    with zipfile.ZipFile(path, "w") as book:
        book.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
        book.writestr("META-INF/container.xml", container, zipfile.ZIP_DEFLATED)
        book.writestr("OEBPS/book.opf", package, zipfile.ZIP_DEFLATED)
        book.writestr("OEBPS/one.xhtml", document, zipfile.ZIP_DEFLATED)
        book.writestr("OEBPS/levels.png", levels_png(), zipfile.ZIP_DEFLATED)


def check_picture(app: str, bn_bundle: str, bn_trace: str, image: Path, work: Path, epub_alone: bool) -> None:
    """A picture standing by itself is shown from the EPUB beside its bundle, its own size, in the middle of the
    page, each pixel the level it was, and nothing else on the page; and from the cache the next time. With the
    EPUB alone on the card, the same from the bundle the viewer makes of it."""
    name = "epub-card" if epub_alone else "picture-card"
    card = work / name
    shutil.rmtree(card, ignore_errors=True)
    (card / "pages").mkdir(parents=True)
    book = work / "picture.epub"
    picture_book(book)
    bundle = card / "pages" / "picture.bundle"
    if not epub_alone:
        made = pages_tool.run(bn_bundle, "make", book, bundle)
        expect(made.returncode == 0, f"making the picture's bundle ended with {made.returncode}")
        imported = pages_tool.run(bn_bundle, "import", book, bundle, "all")
        expect(imported.returncode == 0, f"importing the picture's book ended with {imported.returncode}")
    shutil.copyfile(book, card / "pages" / "picture.epub")
    left = PICTURE_MARGIN + (PAGE_WIDTH - 2 * PICTURE_MARGIN - PICTURE_WIDTH) // 2
    said: list[list[str]] = []
    made_said: list[list[str]] = []
    given_up: list[list[str]] = []
    for time in ("first", "again"):
        lines: list[str] = []
        pictures: list[Path] = []
        for seconds in (3, 10, 30):
            for old in work.glob(f"{name}-panel-*.png"):
                old.unlink()
            environment = {**os.environ, "BN_STORAGE": str(card), "BN_BOOK": str(image), "BN_DISPLAY_SPEED": "10",
                           "BN_DISPLAY_OUT": str(work / f"{name}-panel"), "BN_SERIAL_OUT": str(work / f"{name}.bin"),
                           "BN_BOOK_MARGIN": str(PICTURE_MARGIN)}
            for variable in ("BN_INPUT", "BN_TEXT", "BN_BOOK_TOUR"):
                environment.pop(variable, None)
            done = run([app, "--run-ms", str(seconds * 1000)], env=environment)
            expect(done.returncode == 0, f"the run with a picture ended with {done.returncode}: {done.stderr!r}")
            lines = log_lines(bn_trace, work / f"{name}.bin")
            pictures = sorted(work.glob(f"{name}-panel-*.png"))
            if pages_said(lines) and len(pictures) >= 2:
                break
        expect(pages_said(lines) and len(pictures) >= 2, f"the page with a picture was not shown ({time}): {lines}")
        said.append([line for line in lines if line.startswith("book: picture ")])
        made_said.append([line for line in lines if line.startswith("book: picture.bundle: its bundle made in ")
                          or line.startswith("book: chapter 1 imported in ")])
        given_up.append([line for line in lines if line.startswith("book: the viewer frees all the memory it can")])
        # After the gray pass: the ink of each pixel of the page.
        depth, rows = read_png(pictures[-1])
        expect(depth == 2, f"the page with a picture is shown in {depth} bit a pixel")
        page = page_of(rows, 3)
        top = next((y for y in range(PAGE_HEIGHT) if any(page[y])), None)
        expect(top is not None, f"nothing is on the page with a picture ({time})")
        for y in range(PAGE_HEIGHT):
            for x in range(PAGE_WIDTH):
                inside = left <= x < left + PICTURE_WIDTH and top <= y < top + PICTURE_HEIGHT
                wanted = 3 - picture_level(x - left, y - top) if inside else 0
                expect(page[y][x] == wanted, f"the page with a picture has ink {page[y][x]} at {x},{y}, "
                       f"not {wanted} ({time}; the picture from {left},{top})")
        expect(top == PICTURE_MARGIN, f"the picture's top is at {top}, not at the page's margin")
    expect(len(said[0]) == 1 and re.fullmatch(
        rf"book: picture 1 of 1, {PICTURE_WIDTH}x{PICTURE_HEIGHT}: made from a PNG, gray, read at "
        rf"{PICTURE_WIDTH}x{PICTURE_HEIGHT} in \d+ ms: reading \d+ ms, scaling \d+ ms, dithering \d+ ms, "
        r"keeping \d+ ms", said[0][0]) is not None, f"the picture made said {said[0]}")
    expect(said[1] == [f"book: picture 1 of 1, {PICTURE_WIDTH}x{PICTURE_HEIGHT}: from the cache"],
           f"the picture shown again said {said[1]}")
    # The bundle made, and its chapter imported, the first time and not again.
    expect(len(made_said[0]) == (2 if epub_alone else 0) and not made_said[1],
           f"of a bundle made and a chapter imported, the runs said {made_said}")
    # The desktop simulates an X4 here, which has no PSRAM, so the viewer frees
    # its memory to make the bundle, and again to import the chapter.
    expect(len(given_up[0]) == (2 if epub_alone else 0) and not given_up[1],
           f"of the memory given up to import, the runs said {given_up}")
    expect(bundle.is_file(), "the picture's bundle is not on the card")


def main() -> int:
    if len(sys.argv) != 9:
        print(__doc__, file=sys.stderr)
        return 2
    app, bn_bundle, bn_pages, bn_font, bn_trace = sys.argv[1:6]
    fonts, table, work = Path(sys.argv[6]).resolve(), sys.argv[7], Path(sys.argv[8]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    (work / "card" / "pages").mkdir(parents=True)
    try:
        # The image.
        preset = work / "courier.preset"
        preset.write_text(f"sizes {' '.join(str(size) for size in SIZES)}\n"
                          f"serif regular {fonts / 'CourierPrime-Regular.ttf'}\n"
                          f"serif bold    {fonts / 'CourierPrime-Bold.ttf'}\n"
                          "characters U+0020-U+007E\n")
        image = work / "courier.bnfn"
        done = run([bn_font, "build", preset, "--out", image])
        expect(done.returncode == 0, f"bn-font build ended with {done.returncode}: {done.stderr!r}")
        # The ink of a page is added up a glyph at a time, so its text is of
        # the letters whose pictures keep to where the pen moves for them, in
        # every face: no two then lie over one another.
        faces = glyph_faces(bn_font, image, "".join(chr(code) for code in range(0x20, 0x7F)))
        expect(len(faces) == 2 * len(SIZES), f"the image has {len(faces)} faces")

        def keeps(character: str) -> bool:
            return all(character in face and face[character]["left"] >= 0 and
                       (face[character]["left"] + face[character]["width"]) * 4 <= face[character]["advance"]
                       for face in faces.values())

        usable = [word for word in WORDS if all(keeps(character) for character in word)]
        expect(len(usable) >= 60 and any(len(word) > 9 for word in usable),
               f"only {len(usable)} of the words are of letters that keep to their places")
        chapters = {0: first_chapter(usable), 2: last_chapter()}
        letters = "".join(thing[1].decode() for chapter in chapters.values() for thing in chapter["things"]
                          if thing[0] == "text") + "-"
        for character in set(letters) - {" "}:
            expect(keeps(character), f"the picture of {character!r} is wider than the pen moves for it in some face: "
                   f"the text here was written without such letters")

        # The book: three documents at the least, the middle one, and every
        # one after the third, with nothing in them. One left as it is made,
        # not imported, would be imported by the viewer, which would say it
        # could not be: the book's EPUB is not on the card.
        book = epub_tool.books(work)[0]
        bundle = work / "card" / "pages" / "book.bundle"
        ran = pages_tool.run(bn_bundle, "make", book, bundle, "--written", 1_795_000_000)
        expect(ran.returncode == 0, f"making the bundle ended with {ran.returncode}")
        documents = int(re.search(rb"documents=(\d+)", ran.stdout).group(1))
        expect(documents >= 3, f"the book has {documents} documents")
        for number, chapter in chapters.items():
            described = work / f"chapter-{number}.txt"
            described.write_bytes(segment_tool.to_text(chapter))
            wrote = pages_tool.run(bn_bundle, "write-chapter", bundle, number, described)
            expect(wrote.returncode == 0, f"write-chapter {number} ended with {wrote.returncode}: "
                   f"{wrote.stderr.decode()!r}")
        nothing = work / "chapter-nothing.txt"
        nothing.write_bytes(b"chapter whole 0 0\n")
        for number in range(documents):
            if number not in chapters:
                wrote = pages_tool.run(bn_bundle, "write-chapter", bundle, number, nothing)
                expect(wrote.returncode == 0 and b"blocks=0 " in wrote.stdout,
                       f"write-chapter {number}, of nothing, ended with {wrote.returncode}: {wrote.stdout!r}")

        # The pages, as bn-pages has them: down from the first chapter's
        # start to its end, at each size.
        def geometry(size: int) -> list:
            return ["--fonts", image, "--size", size, "--width", TEXT_WIDTH * 4, "--height", TEXT_HEIGHT, "--table",
                    table]

        def tool_page(*asked, size: int = SIZES[1]) -> dict:
            page = pages_tool.page_printed(pages_tool.run(bn_pages, *asked, *geometry(size)), f"bn-pages {asked}")
            expect(page is not None, f"bn-pages {asked} found no page")
            return page

        down = [tool_page("forward", bundle, 0, 0, 0)]
        while down[-1]["to"] != "end":
            block, into = down[-1]["to"].split("+")
            down.append(tool_page("forward", bundle, 0, block, into))
        expect(3 <= len(down) <= 8, f"the first chapter is {len(down)} pages")
        expect(sum(1 for page in down for line in page["text"] if line["hyphen"]) > 0, "no word was broken")
        last = tool_page("forward", bundle, 2, 0, 0)
        above = tool_page("back", bundle, 0, "end")
        small = tool_page("page", bundle, 0, "block", *down[1]["from"].split("+"), size=SIZES[0])

        # Down to the end of the book and once more; Up; Right; Left; Down.
        # The page shown after each, the chapter from 0:
        buttons = ["down"] * (len(down) + 1) + ["up", "right", "left", "down"]
        wanted = [(0, page) for page in down] + [(2, last), None, (0, above), (2, last), (0, down[0]), (0, down[1])]
        shown = sum(1 for page in wanted if page is not None)
        lines: list[str] = []
        # The panel is ten times as quick as an X4's, so that the presses
        # need not be seconds apart.
        places = work / "card" / "pages" / ".places"
        for apart in (1500, 5000, 20000):
            for old in work.glob("panel-*.png"):
                old.unlink()
            # Each run from the book's start.
            shutil.rmtree(places, ignore_errors=True)
            presses = ",".join(f"{apart * (step + 1)}:{button}" for step, button in enumerate(buttons))
            environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(image), "BN_BOOK_JUSTIFY": "book",
                           "BN_DISPLAY_OUT": str(work / "panel"), "BN_SERIAL_OUT": str(work / "serial.bin"),
                           "BN_DISPLAY_SPEED": "10", "BN_INPUT": presses}
            for name in ("BN_TEXT", "BN_BOOK_MARGIN"):
                environment.pop(name, None)
            done = run([app, "--run-ms", str(apart * (len(buttons) + 1))], env=environment)
            expect(done.returncode == 0, f"the application ended with {done.returncode}: {done.stderr!r}")
            lines = log_lines(bn_trace, work / "serial.bin")
            said = pages_said(lines)
            # A press that came before a page's grays leaves it without them.
            if len(said) >= shown and all(page["grays"] for page in said):
                break
        pictures = sorted(work.glob("panel-*.png"))
        expect(len(said) == shown and len(pictures) == 2 * shown,
               f"{len(said)} pages were shown, not {shown}, in {len(pictures)} refreshes: {lines}")
        # Held here as well as above: were the grays not read from what was
        # said, no run would be taken as enough but the slowest.
        expect(all(page["grays"] for page in said), f"a page was said to be shown without its grays: {lines}")
        # Every document of the book is imported, and its text is in no
        # family a style sheet names: its body is taken for the serif.
        expect(any(line.startswith("book: book.bundle: ") and f"{documents} chapters, its body serif; read in the "
                   f"serif at {SIZES[1]} px" in line for line in lines), f"what was said of the book: {lines[:2]}")

        # Each page said, beside the tool's.
        expected = [page for page in wanted if page is not None]
        sizes = [SIZES[1]] * shown
        bold_blocks = {0}
        inked = 0
        for at, (page, (chapter, tool), size) in enumerate(zip(said, expected, sizes)):
            what = f"page {at + 1} shown ({page['line']})"
            expect((page["chapter"], page["from"], page["lines"]) == (chapter, tool["from"], tool["lines"]),
                   f"{what} is not the tool's: chapter {chapter} from {tool['from']}, {tool['lines']} lines")
            ink, glyphs = ink_of(tool, faces, bold_blocks if chapter == 0 else set(), size)
            expect(page["glyphs"] == glyphs, f"{what} has not the {glyphs} glyphs of its text")
            depth, black = read_png(pictures[2 * at])
            expect(depth == 1, f"{pictures[2 * at].name} is not in black and white")
            depth, gray = read_png(pictures[2 * at + 1])
            expect(depth == 2, f"{pictures[2 * at + 1].name} has no grays")
            first, second = page_of(black, 1), page_of(gray, 3)
            total = 0
            for y in range(PAGE_HEIGHT):
                for x in range(PAGE_WIDTH):
                    level = second[y][x]
                    expect((first[y][x] != 0) == (level != 0), f"{what}: its two pictures differ at {x}, {y}")
                    if level != 0:
                        expect(MARGIN <= x < PAGE_WIDTH - MARGIN and MARGIN <= y < PAGE_HEIGHT - MARGIN,
                               f"{what}: ink in the margin at {x}, {y}")
                        total += level
            expect(total == ink, f"{what}: {total} of ink on the panel, and {ink} in its text")
            inked += total

        # The first page: the heading in the middle, and the paragraph
        # spread to both sides reaching the right margin.
        first = page_of(read_png(pictures[1])[1], 3)
        tops = []
        top = 0
        for index, line in enumerate(down[0]["text"]):
            top += line["gap"] if index else 0
            tops.append((top, top + line["height"]))
            top += line["height"]

        def reach(index: int) -> tuple[int, int]:
            columns = [x for y in range(MARGIN + tops[index][0], MARGIN + tops[index][1]) for x in range(PAGE_WIDTH)
                       if first[y][x] != 0]
            return min(columns), max(columns)

        heading = [index for index, line in enumerate(down[0]["text"]) if line["block"] == 0]
        expect(len(heading) >= 1, "the heading is not on the first page")
        for index in heading:
            left, right = reach(index)
            expect(abs((left - MARGIN) - (PAGE_WIDTH - MARGIN - 1 - right)) <= SIZES[1] // 3,
                   f"the heading's line {index} is from {left} to {right}, not in the middle")
            expect(left > MARGIN + 8, f"the heading's line {index} begins at the margin")
        spread = [index for index, line in enumerate(down[0]["text"]) if line["block"] == 3 and not line["last"]]
        expect(len(spread) >= 2, "the paragraph spread to both sides is not on the first page")
        for index in spread:
            left, right = reach(index)
            expect(left < MARGIN + 8 and right >= PAGE_WIDTH - MARGIN - 8,
                   f"line {index}, spread to both sides, is from {left} to {right}")
        # The paragraph with a margin of an em and an indent of an em begins
        # that far in, which the reader's limits, as they are by default,
        # leave as it is.
        indented = [index for index, line in enumerate(down[0]["text"]) if line["block"] == 2]
        expect(len(indented) >= 2, "the paragraph with a margin is not on the first page")
        expect(reach(indented[0])[0] >= MARGIN + SIZES[1] * 2 and
               MARGIN + SIZES[1] <= reach(indented[1])[0] < MARGIN + SIZES[1] + 8,
               f"the paragraph with a margin begins at {reach(indented[0])[0]} and {reach(indented[1])[0]}")

        expect(any("nothing after chapter 3 to show" in line for line in lines), f"the book's end was not said: {lines}")
        expect(not any("could not" in line or "nothing to show" in line for line in lines), f"something failed: {lines}")

        # The menu, from where the book was left: the other size chosen
        # (Font, Size, the one above, and back up and out), which sets the
        # page about where the page shown began; and the book chosen again
        # (Books, the book), which opens it where it was left, that page.
        menu_buttons = ["confirm", "confirm", "confirm", "up", "confirm", "back", "back",
                        "confirm", "down", "down", "confirm", "confirm"]
        left_at = small["from"].split("+")
        reopened_small = tool_page("forward", bundle, 0, *left_at, size=SIZES[0])
        menu_wanted = [(down[1], SIZES[1]), (small, SIZES[0]), (reopened_small, SIZES[0])]
        menu_lines: list[str] = []
        for apart in (1500, 5000, 20000):
            presses = ",".join(f"{apart * (step + 1)}:{button}" for step, button in enumerate(menu_buttons))
            environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(image), "BN_BOOK_JUSTIFY": "book",
                           "BN_DISPLAY_SPEED": "10", "BN_SERIAL_OUT": str(work / "menu.bin"), "BN_INPUT": presses}
            for name in ("BN_DISPLAY_OUT", "BN_TEXT", "BN_BOOK_TOUR", "BN_BOOK_MARGIN"):
                environment.pop(name, None)
            done = run([app, "--run-ms", str(apart * (len(menu_buttons) + 1))], env=environment)
            expect(done.returncode == 0, f"the run with the menu ended with {done.returncode}: {done.stderr!r}")
            menu_lines = log_lines(bn_trace, work / "menu.bin")
            if len(pages_said(menu_lines)) >= len(menu_wanted):
                break
        said_menu = pages_said(menu_lines)
        expect([(page["chapter"], page["from"], page["lines"]) for page in said_menu] ==
               [(0, tool["from"], tool["lines"]) for tool, _ in menu_wanted],
               f"the run with the menu showed {said_menu}, not {[tool['from'] for tool, _ in menu_wanted]}")
        for page, (tool, size) in zip(said_menu, menu_wanted):
            expect(page["glyphs"] == ink_of(tool, faces, {0}, size)[1],
                   f"{page['line']} has not the glyphs of its text at {size} px")
        shown_menus = [line for line in menu_lines if line.startswith("book: menu: ")]
        expect(shown_menus[:3] == ["book: menu: Menu, 3 items, the mark on 1", "book: menu: Font, 2 items, the mark on 1",
                                   f"book: menu: Size, {len(SIZES)} items, the mark on 2"],
               f"the menu's lists were shown as {shown_menus}")
        expect(any(f"read in the serif at {SIZES[0]} px" in line for line in menu_lines),
               f"the size was not said: {menu_lines}")
        expect(menu_lines.count("book: the menu is closed") == 2, f"the menu was not closed twice: {menu_lines}")
        expect(any(line == f"book: where it was left: chapter 1 at {small['from']}" for line in menu_lines),
               f"the book chosen in the menu was not opened where it was left: {menu_lines}")

        # The next run, with nothing pressed: where the book was left, in
        # the size a run begins with.
        environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(image), "BN_BOOK_JUSTIFY": "book",
                       "BN_DISPLAY_SPEED": "10", "BN_SERIAL_OUT": str(work / "again.bin")}
        for name in ("BN_DISPLAY_OUT", "BN_INPUT", "BN_TEXT", "BN_BOOK_TOUR", "BN_BOOK_MARGIN"):
            environment.pop(name, None)
        again: list[dict] = []
        for seconds in (2, 8, 30):
            done = run([app, "--run-ms", str(seconds * 1000)], env=environment)
            expect(done.returncode == 0, f"the run after ended with {done.returncode}: {done.stderr!r}")
            again = pages_said(log_lines(bn_trace, work / "again.bin"))
            if again:
                break
        reopened = tool_page("forward", bundle, 0, *left_at)
        expect(len(again) == 1 and (again[0]["chapter"], again[0]["from"], again[0]["lines"]) ==
               (0, reopened["from"], reopened["lines"]),
               f"the run after showed {again}, not the page where the book was left, {reopened['from']}")

        # Down twice and Power at once, and Power again: the run woken from
        # sleep opens the book at the page last shown before it slept.
        slept: list[str] = []
        for apart in (1500, 5000, 20000):
            shutil.rmtree(places, ignore_errors=True)
            presses = f"{apart}:down,{2 * apart}:down,{2 * apart + 50}:power,{3 * apart}:power"
            environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(image), "BN_BOOK_JUSTIFY": "book",
                           "BN_DISPLAY_SPEED": "10", "BN_SERIAL_OUT": str(work / "slept.bin"), "BN_INPUT": presses}
            for name in ("BN_DISPLAY_OUT", "BN_TEXT", "BN_BOOK_TOUR", "BN_BOOK_MARGIN"):
                environment.pop(name, None)
            done = run([app, "--run-ms", str(4 * apart)], env=environment)
            expect(done.returncode == 0, f"the run with a sleep ended with {done.returncode}: {done.stderr!r}")
            slept = log_lines(bn_trace, work / "slept.bin")
            woken = [at for at, line in enumerate(slept) if line.startswith("book: where it was left: ")]
            if woken and pages_said(slept[woken[0]:]):
                break
        woken = [at for at, line in enumerate(slept) if line.startswith("book: where it was left: ")]
        expect(len(woken) == 1, f"the run woken from sleep did not open the book where it was left: {slept}")
        before, after = pages_said(slept[:woken[0]]), pages_said(slept[woken[0]:])
        expect(len(before) >= 2 and after and after[0]["from"] == before[-1]["from"] and
               after[0]["chapter"] == before[-1]["chapter"],
               f"woken at {after[:1]}, not at the last page shown before the sleep, {before[-1:]}")

        # By itself: six pages on and two back, and it says when it is done.
        toured = []
        for seconds in (8, 30, 120):
            environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(image), "BN_BOOK_JUSTIFY": "book",
                           "BN_BOOK_TOUR": "1", "BN_DISPLAY_SPEED": "20", "BN_SERIAL_OUT": str(work / "tour.bin")}
            for name in ("BN_DISPLAY_OUT", "BN_INPUT", "BN_TEXT", "BN_BOOK_MARGIN"):
                environment.pop(name, None)
            done = run([app, "--run-ms", str(seconds * 1000)], env=environment)
            expect(done.returncode == 0, f"the tour ended with {done.returncode}: {done.stderr!r}")
            toured = log_lines(bn_trace, work / "tour.bin")
            if any(line == "book: the tour is done." for line in toured):
                break
        expect(toured and toured[-1] == "book: the tour is done.", f"the tour did not end: {toured[-3:]}")
        expect(len(pages_said(toured)) == 8, f"the tour showed {len(pages_said(toured))} pages")

        # An image that is none.
        environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(work / "no-such-image.bnfn")}
        environment.pop("BN_TEXT", None)
        done = run([app, "--run-ms", "100"], env=environment)
        expect(done.returncode == 2 and b"BN_BOOK: cannot read" in done.stderr,
               f"an image that is not there: {done.returncode} {done.stderr!r}")
        # A margin that is no number.
        environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_BOOK": str(image), "BN_BOOK_MARGIN": "wide"}
        environment.pop("BN_TEXT", None)
        done = run([app, "--run-ms", "100"], env=environment)
        expect(done.returncode == 2 and b"BN_BOOK_MARGIN: wide is no number of pixels" in done.stderr,
               f"a margin that is no number: {done.returncode} {done.stderr!r}")

        check_picture(app, bn_bundle, bn_trace, image, work, False)
        check_picture(app, bn_bundle, bn_trace, image, work, True)
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"book viewer: {shown} pages shown and held to bn-pages' and to their text's ink ({inked} in all); "
          f"a tour of {len(pages_said(toured))} pages; a picture shown from its EPUB and from the cache")
    return 0


if __name__ == "__main__":
    sys.exit(main())
