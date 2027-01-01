#!/usr/bin/env python3
"""End-to-end check of the book viewer in the desktop application, run by CTest.

`bn-font` builds a fonts image from a real font, Courier Prime, which the
build downloads: its regular as the serif and its bold as the serif's
bold, at two sizes. `bn-bundle` makes the bundle of a book and writes into
it two chapters that this test describes: a centered heading in bold, and
paragraphs with margins and an indent, one of them justified, enough for
several pages. It writes an empty document between them, and writes every
other document as empty too, so that no chapter is left for the viewer to
import. The test runs the desktop application with BN_BOOK naming the image
and BN_BOOK_JUSTIFY set to book, so that the viewer justifies lines as the
book asks, over a folder that stands for the card, with the book's EPUB in
its books folder and the bundle where `bn-bundle card-path` says the viewer
keeps it. It presses
the buttons: Down through the first chapter into the second, and once
more, where there is nothing to show; Up; Right; Left; Down. The simulated
X4 saves a picture of its panel at each refresh. A second run goes
through the menu.

What the test checks:

  - the pages that the viewer logs showing as it goes down are the pages
    that `bn-pages` prints for the same bundle in the same image: each
    begins where the page before it ends in `bn-pages`, and has as many
    lines. `bn-pages` runs the pager over the same face setting, so this
    checks that the viewer drives the pager and the face setting as the
    tool does, on a page of the same size; another test checks a block's
    record against a second, independent computation;
  - the panel shows the page's text: the ink of each picture, summed, is
    the ink of every character that `bn-pages` prints for the page's
    lines, in the regular or the bold face as the line's block has it,
    plus a hyphen for each line that ends with one, with each glyph's ink
    from `bn-font info`; and the viewer logs placing as many glyphs;
  - a page's two pictures agree, and the ink stays within the page's
    margins, the 8 pixels that the application leaves around the text;
  - the heading is centered on the page, and every line of the justified
    paragraph but the last reaches the right margin;
  - Down at the book's end shows nothing new, and the viewer logs that; Up
    from the second chapter's first page shows the first chapter's last
    page, as `bn-pages back ... end` prints it; Right and Left go to the
    starts of chapters, skipping the empty document;
  - in the menu, opened where the book was left: choosing the other size
    lays out the page around the place where the page shown began, as
    `bn-pages page` prints it, and choosing the book opens it again where
    it was left, which is that page; the viewer logs each list as it shows
    it, and the menu as it closes it;
  - on a T5, with a copy of the card: a touch on the right of the page is
    the next page, one on its left third the page before, and one in the
    middle turns forward. A swipe down opens the menu, Back closes it,
    and choosing Sleep on battery saves the page for the next start;
  - the viewer saves where the book was left and its settings: the next
    run, with no button pressed, opens the book there, in the size chosen
    in the menu, and logs the settings it read; and after Down twice
    and Power immediately after, the run woken from sleep opens the book
    at the page last shown before the sleep;
  - on the battery, with no press for as long as BN_BOOK_SLEEP_MS sets, the
    application puts the device to sleep by itself, and the run that Power
    starts opens the book at the page last shown; on USB power, the same
    run stays awake;
  - with BN_BOOK_TOUR the viewer goes through pages by itself and logs
    when it is done; and the application reports an image that it cannot
    read, and a BN_BOOK_MARGIN or a BN_BOOK_SLEEP_MS that is not a number;
  - for a book that `bn-bundle` makes and imports from an EPUB written
    here, which holds a picture that stands by itself in the middle of its
    page (a PNG of the panel's four grays, also written here), the viewer
    shows the picture from the book's EPUB: at its own size, at
    the page's top margin and centered across, with the margin that
    BN_BOOK_MARGIN sets, each pixel at the level it had and nothing else on
    the page, and the viewer logs that it made the picture; the next run
    shows it the same way from the cache, and logs that;
  - and with that EPUB alone on a card, the viewer makes its bundle and
    imports its chapter, freeing its memory for each as on an X4, which
    has no PSRAM, logs that, and uses the desktop worker to dither the
    picture, showing it identically, pixel for pixel. The next run opens
    the bundle that the viewer made, rebuilds nothing, and shows the
    picture from the cache.

The test times the presses by the clock, not by the application's turns,
and repeats a run that has not shown everything in time with more time.

usage: book_viewer.py APP BN_BUNDLE BN_PAGES BN_FONT BN_TRACE FONT_DIR TABLE WORK_DIR
"""

from __future__ import annotations

import re
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import epub_tool  # noqa: E402
import pages_tool  # noqa: E402
from reference.segment import to_text  # noqa: E402
from support import Failure, expect, log_lines, run, run_application  # noqa: E402

SIZES = (22, 30)
MARGIN = 8  # What the application leaves around the text when BN_BOOK_MARGIN is not set.
# The X4's panel, in its own orientation, and the page in its reading
# orientation: the panel rotated a quarter turn clockwise.
PANEL_WIDTH, PANEL_HEIGHT = 800, 480
PAGE_WIDTH, PAGE_HEIGHT = PANEL_HEIGHT, PANEL_WIDTH
TEXT_WIDTH, TEXT_HEIGHT = PAGE_WIDTH - 2 * MARGIN, PAGE_HEIGHT - 2 * MARGIN
PICTURE_MARGIN = 20  # The margin that BN_BOOK_MARGIN sets for the page with a picture.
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
    """A centered heading in bold; a paragraph in the default style; one with a margin and an indent; one
    justified; and more paragraphs, enough for several pages."""
    things: list[tuple] = []
    things += [("block", 2, 2, 10, {"align": ((CENTRE,), True)}), ("style", BOLD, 0, 0, False, 0, 1000, 0),
               ("text", b"The first chapter"), ("end",)]
    things += pages_tool.plain(1, 20, words(usable, 1, 16))
    things += pages_tool.plain(1, 30, words(usable, 2, 16), {"left": ((64, 0, 0), True),
                                                            "indent": ((64, 0, 0), True)})
    things += pages_tool.plain(1, 40, words(usable, 3, 90), {"align": ((JUSTIFIED,), True)})
    for number in range(8):
        paragraph = pages_tool.plain(1, 50 + 10 * number, words(usable, 10 + number, 70))
        if number == 5:
            # The id that the second entry of the book's contents points to.
            paragraph.insert(1, ("id", b"s0"))
        things += paragraph
    return {"state": "whole", "reason": 0, "source_bytes": 500, "languages": [], "sizes": {}, "things": things}


def last_chapter() -> dict:
    things = pages_tool.plain(1, 10, b"The last chapter is one line.")
    return {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {}, "things": things}


def pages_said(lines: list[str]) -> list[dict]:
    """Each page that the viewer logs showing, and whether it showed the page with its grays: the viewer logs the
    panel's times on the line after the page's own."""
    said = []
    for at, line in enumerate(lines):
        if match := PAGE.match(line):
            chapter, block, into, count, glyphs = (int(number) for number in match.groups())
            panel = lines[at + 1] if at + 1 < len(lines) and lines[at + 1].startswith("book: the panel: ") else ""
            said.append({"chapter": chapter - 1, "from": f"{block}+{into}", "lines": count, "glyphs": glyphs,
                         "grays": "gray pass" in panel, "line": line})
    return said


def touches_said(lines: list[str]) -> list[str]:
    """The touches and swipes that the viewer logged."""
    return [line for line in lines if line.startswith(("book: a touch at ", "book: a swipe down from "))]


def read_png(path: Path) -> tuple[int, list[list[int]]]:
    """A panel picture's bits per pixel, and its rows, with each pixel's level from 0 for black. The simulated panel
    writes one bit per pixel while it shows only black and white and two once it shows grays, uncompressed, with a
    filter byte of none before each row."""
    data = path.read_bytes()
    expect(data[:8] == b"\x89PNG\r\n\x1a\n", f"{path} is not a PNG file")
    at, idat, width, height, depth = 8, b"", 0, 0, 0
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        if kind == b"IHDR":
            width, height, depth = struct.unpack(">IIB", body[:9])
            expect(depth in (1, 2), f"{path} is not one or two bits per pixel")
        elif kind == b"IDAT":
            idat += body
        at += 12 + length
    expect((width, height) == (PANEL_WIDTH, PANEL_HEIGHT), f"{path} is {width} by {height}")
    raw = zlib.decompress(idat)
    row_bytes = (width * depth + 7) // 8
    top = (1 << depth) - 1
    rows = []
    for y in range(height):
        line = raw[y * (row_bytes + 1):(y + 1) * (row_bytes + 1)]
        expect(line[0] == 0, f"{path}: a row has a filter")
        rows.append([(line[1 + x * depth // 8] >> (8 - depth - x * depth % 8)) & top for x in range(width)])
    return depth, rows


def page_of(rows: list[list[int]], lightest: int) -> list[list[int]]:
    """The ink of each pixel of the page, from 0 for paper: the panel's rows rotated back a quarter turn, so that
    the page's top is the panel's left."""
    return [[lightest - rows[PANEL_HEIGHT - 1 - x][y] for x in range(PAGE_WIDTH)] for y in range(PAGE_HEIGHT)]


def ink_of(page: dict, faces: dict, bold_blocks: set, size: int) -> tuple[int, int]:
    """The ink of a page as bn-pages prints it, and how many glyphs the page has."""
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
    """For each face of the image, by kind, style and size, what `bn-font info` prints for each character."""
    asked = [f"U+{ord(character):04X}" for character in sorted(set(characters))]
    done = run(bn_font, "info", image, "--glyphs", *asked)
    expect(done.returncode == 0, f"bn-font info exited with {done.returncode}: {done.stderr!r}")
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

# Large enough for a dithering job and a final partial batch.
PICTURE_WIDTH, PICTURE_HEIGHT = 100, 100
PICTURE_GRAYS = (0, 85, 170, 255)  # The panel's four levels, as grays.


def picture_level(x: int, y: int) -> int:
    """The level of the test picture's pixel: one of the four levels, so that the picture, made at its own size in
    four levels, comes out unchanged."""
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
    """A book of one document: the picture by itself, in a centered block."""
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
    # Reach the 8 KiB threshold for parsing on the worker without adding any ink.
    comments = "<!--x-->" * 1024
    document = ('<?xml version="1.0" encoding="UTF-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head>'
                f'{comments}<title>t</title></head><body><div style="text-align: center"><img src="levels.png" alt=""/></div>'
                '</body></html>')
    with zipfile.ZipFile(path, "w") as book:
        book.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
        book.writestr("META-INF/container.xml", container, zipfile.ZIP_DEFLATED)
        book.writestr("OEBPS/book.opf", package, zipfile.ZIP_DEFLATED)
        book.writestr("OEBPS/one.xhtml", document, zipfile.ZIP_DEFLATED)
        book.writestr("OEBPS/levels.png", levels_png(), zipfile.ZIP_DEFLATED)


def card_bundle(bn_bundle: str, card: Path, epub: str, make_folders: bool = True) -> Path:
    """Where the viewer keeps the bundle of the EPUB at `epub` on the card, as `bn-bundle card-path` says; with
    `make_folders`, the folders above it are made."""
    said = run(bn_bundle, "card-path", epub)
    expect(said.returncode == 0, f"bn-bundle card-path {epub} exited with {said.returncode}")
    path = card / said.stdout.decode().splitlines()[0].lstrip("/")
    if make_folders:
        path.parent.mkdir(parents=True, exist_ok=True)
    return path


def run_viewer(app: str, milliseconds: int, card: Path, image: Path, **settings: object) -> subprocess.CompletedProcess:
    """Runs the viewer with the books on `card` and the fonts in `image`.

    Leaves out the lines above and below each page unless `settings` ask for
    them, so that a page's glyphs and ink are its text's alone, as bn-pages
    prints it.
    """
    return run_application(app, milliseconds, **{"BN_STORAGE": card, "BN_BOOK": image, "BN_BOOK_CHROME": "off",
                                                 "BN_DISPLAY_SPEED": 10, **settings})


def check_picture(app: str, bn_bundle: str, bn_trace: str, image: Path, work: Path, epub_alone: bool) -> None:
    """Checks that the viewer shows a picture that stands by itself from the EPUB beside its bundle: at its own
    size, in the middle of the page, each pixel at the level it had, and nothing else on the page; and that it
    shows the picture from the cache the next time. With the EPUB alone on the card, checks the same with the
    bundle that the viewer makes from the EPUB."""
    name = "epub-card" if epub_alone else "picture-card"
    card = work / name
    shutil.rmtree(card, ignore_errors=True)
    (card / "books").mkdir(parents=True)
    book = work / "picture.epub"
    picture_book(book)
    # On a card with the EPUB alone, the viewer makes the folders.
    bundle = card_bundle(bn_bundle, card, "/books/picture.epub", make_folders=not epub_alone)
    if not epub_alone:
        made = run(bn_bundle, "make", book, bundle)
        expect(made.returncode == 0, f"bn-bundle make for the picture's book exited with {made.returncode}")
        imported = run(bn_bundle, "import", book, bundle, "all")
        expect(imported.returncode == 0, f"bn-bundle import for the picture's book exited with {imported.returncode}")
    shutil.copyfile(book, card / "books" / "picture.epub")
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
            choose = {"BN_INPUT": "500:confirm"} if time == "first" else {}
            if epub_alone:
                choose["BN_IMPORT_JOBS"] = "1"
                choose["BN_PICTURE_JOBS"] = "1"
            done = run_viewer(app, seconds * 1000, card, image, **choose, BN_DISPLAY_OUT=work / f"{name}-panel",
                              BN_SERIAL_OUT=work / f"{name}.bin", BN_BOOK_MARGIN=PICTURE_MARGIN)
            expect(done.returncode == 0,
                   f"the desktop application, run with a picture, exited with {done.returncode}: {done.stderr!r}")
            lines = log_lines(bn_trace, work / f"{name}.bin", "book: ")
            pictures = sorted(work.glob(f"{name}-panel-*.png"))
            if pages_said(lines) and len(pictures) >= 2:
                break
        expect(pages_said(lines) and len(pictures) >= 2,
               f"the viewer did not show the page with a picture ({time}): {lines}")
        said.append([line for line in lines if line.startswith("book: picture ")])
        made_said.append([line for line in lines if line.startswith("book: picture.epub: its bundle made in ")
                          or line.startswith("book: chapter 1 imported in ")])
        given_up.append([line for line in lines if line.startswith("book: the viewer frees ")])
        # After the gray pass: the ink of each pixel of the page.
        depth, rows = read_png(pictures[-1])
        expect(depth == 2, f"the viewer shows the page with a picture at {depth} bits per pixel")
        page = page_of(rows, 3)
        top = next((y for y in range(PAGE_HEIGHT) if any(page[y])), None)
        expect(top is not None, f"the page with a picture is blank ({time})")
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
        r"caching \d+ ms", said[0][0]) is not None, f"the viewer logged {said[0]} when it made the picture")
    expect(said[1] == [f"book: picture 1 of 1, {PICTURE_WIDTH}x{PICTURE_HEIGHT}: from the cache"],
           f"the viewer logged {said[1]} when it showed the picture again")
    # The viewer makes the bundle and imports its chapter the first time, and not again.
    expect(len(made_said[0]) == (2 if epub_alone else 0) and not made_said[1],
           f"the runs logged {made_said} about making the bundle and importing the chapter")
    # The desktop simulates an X4 here, which has no PSRAM, so the viewer frees
    # its pages' memory to make the bundle, and again to import the chapter.
    # The importer fits beside the panel's memory, so it frees nothing more.
    pages_given_up = ["book: the viewer frees its pages' memory to make the book's bundle",
                      "book: the viewer frees its pages' memory to import the chapter"]
    expect(given_up[0] == (pages_given_up if epub_alone else []) and not given_up[1],
           f"the runs logged {given_up} about freeing memory to import")
    expect(bundle.is_file(), "the picture's bundle is not on the card")


def main() -> int:
    if len(sys.argv) != 9:
        print(__doc__, file=sys.stderr)
        return 2
    app, bn_bundle, bn_pages, bn_font, bn_trace = sys.argv[1:6]
    fonts, table, work = Path(sys.argv[6]).resolve(), sys.argv[7], Path(sys.argv[8]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    (work / "card" / "books").mkdir(parents=True)
    try:
        # The image.
        preset = work / "courier.preset"
        preset.write_text(f"sizes {' '.join(str(size) for size in SIZES)}\n"
                          f"serif regular {fonts / 'CourierPrime-Regular.ttf'}\n"
                          f"serif bold    {fonts / 'CourierPrime-Bold.ttf'}\n"
                          "characters U+0020-U+007E\n")
        image = work / "courier.bnfn"
        done = run(bn_font, "build", preset, "--out", image)
        expect(done.returncode == 0, f"bn-font build exited with {done.returncode}: {done.stderr!r}")
        # The test adds up a page's ink one glyph at a time, so the text uses
        # only letters whose pictures stay within the distance the pen moves
        # for them, in every face: then no two glyphs overlap.
        faces = glyph_faces(bn_font, image, "".join(chr(code) for code in range(0x20, 0x7F)))
        expect(len(faces) == 2 * len(SIZES), f"the image has {len(faces)} faces")

        def keeps(character: str) -> bool:
            return all(character in face and face[character]["left"] >= 0 and
                       (face[character]["left"] + face[character]["width"]) * 4 <= face[character]["advance"]
                       for face in faces.values())

        usable = [word for word in WORDS if all(keeps(character) for character in word)]
        expect(len(usable) >= 60 and any(len(word) > 9 for word in usable),
               f"only {len(usable)} of the words use only letters that stay within their advance")
        chapters = {0: first_chapter(usable), 2: last_chapter()}
        letters = "".join(thing[1].decode() for chapter in chapters.values() for thing in chapter["things"]
                          if thing[0] == "text") + "-"
        for character in set(letters) - {" "}:
            expect(keeps(character), f"the glyph of {character!r} is wider than its advance in some face: "
                   f"the test's text must not use such letters")

        # The book: at least three documents, of which the middle one, and
        # every one after the third, are empty. The viewer would import a
        # document left as `make` leaves it, not imported.
        book = epub_tool.books(work)[0]
        shutil.copyfile(book, work / "card" / "books" / "book.epub")
        bundle = card_bundle(bn_bundle, work / "card", "/books/book.epub")
        ran = run(bn_bundle, "make", book, bundle, "--written", 1_795_000_000)
        expect(ran.returncode == 0, f"bn-bundle make exited with {ran.returncode}")
        documents = int(re.search(rb"documents=(\d+)", ran.stdout).group(1))
        expect(documents >= 3, f"the book has {documents} documents")
        for number, chapter in chapters.items():
            described = work / f"chapter-{number}.txt"
            described.write_bytes(to_text(chapter))
            wrote = run(bn_bundle, "write-chapter", bundle, number, described)
            expect(wrote.returncode == 0, f"write-chapter {number} exited with {wrote.returncode}: "
                   f"{wrote.stderr.decode()!r}")
        nothing = work / "chapter-nothing.txt"
        nothing.write_bytes(b"chapter whole 0 0\n")
        for number in range(documents):
            if number not in chapters:
                wrote = run(bn_bundle, "write-chapter", bundle, number, nothing)
                expect(wrote.returncode == 0 and b"blocks=0 " in wrote.stdout,
                       f"write-chapter {number}, with an empty chapter, exited with {wrote.returncode}: "
                       f"{wrote.stdout!r}")

        # The pages as bn-pages prints them: forward from the first
        # chapter's start to its end, at each size.
        def geometry(size: int) -> list:
            return ["--fonts", image, "--size", size, "--width", TEXT_WIDTH * 4, "--height", TEXT_HEIGHT, "--table",
                    table]

        def tool_page(*asked, size: int = SIZES[1]) -> dict:
            page = pages_tool.page_printed(run(bn_pages, *asked, *geometry(size)), f"bn-pages {asked}")
            expect(page is not None, f"bn-pages {asked} found no page")
            return page

        down = [tool_page("forward", bundle, 0, 0, 0)]
        while down[-1]["to"] != "end":
            block, into = down[-1]["to"].split("+")
            down.append(tool_page("forward", bundle, 0, block, into))
        expect(3 <= len(down) <= 8, f"the first chapter has {len(down)} pages")
        expect(sum(1 for page in down for line in page["text"] if line["hyphen"]) > 0, "bn-pages hyphenated no word")
        last = tool_page("forward", bundle, 2, 0, 0)
        above = tool_page("back", bundle, 0, "end")
        small = tool_page("page", bundle, 0, "block", *down[1]["from"].split("+"), size=SIZES[0])

        # Choose from the library on a fresh card. The page comparisons
        # below start a new run with the chosen book already saved.
        done = run_viewer(app, 5000, work / "card", image, BN_INPUT="500:confirm",
                          BN_SERIAL_OUT=work / "library.bin")
        expect(done.returncode == 0, f"the library run failed: {done.stderr!r}")
        library = log_lines(bn_trace, work / "library.bin")
        expect("library: 1 book, the mark on 1" in library, f"no library at startup: {library}")
        expect(any(line.startswith("book: its settings are saved") for line in library),
               f"the chosen book was not saved: {library}")

        # Down to the last page and once more, which shows the end of the
        # book; Up, which returns to the last page; Up; Right; Left; Down. The
        # page shown after each press, with chapters counted from 0:
        buttons = ["down"] * (len(down) + 1) + ["up", "up", "right", "left", "down"]
        wanted = [(0, page) for page in down] + [(2, last), None, (2, last), (0, above), (2, last), (0, down[0]),
                                                 (0, down[1])]
        shown = sum(1 for page in wanted if page is not None)
        lines: list[str] = []
        pictures: list[Path] = []
        # The panel is ten times as fast as an X4's, so that the presses
        # need not be seconds apart.
        places = work / "card" / ".biblionaut" / "places"
        for apart in (1500, 5000, 20000):
            for old in work.glob("panel-*.png"):
                old.unlink()
            # Each run opens the book at its start.
            shutil.rmtree(places, ignore_errors=True)
            presses = ",".join(f"{apart * (step + 1)}:{button}" for step, button in enumerate(buttons))
            done = run_viewer(app, apart * (len(buttons) + 1), work / "card", image, BN_BOOK_JUSTIFY="book",
                              BN_DISPLAY_OUT=work / "panel", BN_SERIAL_OUT=work / "serial.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the desktop application exited with {done.returncode}: {done.stderr!r}")
            lines = log_lines(bn_trace, work / "serial.bin", "book: ")
            said = pages_said(lines)
            # Each page takes two refreshes, and so does the end of the book. A
            # press that arrives before their grays leaves them without those.
            pictures = sorted(work.glob("panel-*.png"))
            if len(pictures) >= 2 * len(wanted) and all(page["grays"] for page in said):
                break
        expect(len(said) == shown and len(pictures) == 2 * len(wanted),
               f"the viewer showed {len(said)} pages, not {shown}, in {len(pictures)} refreshes: {lines}")
        end = 2 * wanted.index(None)
        ink = sum(level != 0 for row in page_of(read_png(pictures[end])[1], 1) for level in row)
        expect(ink > 0, "the panel shows nothing at the end of the book")
        del pictures[end:end + 2]
        # Checked here as well as above: if the test failed to read the
        # grays from the log, it would accept no run but the slowest.
        expect(all(page["grays"] for page in said), f"the viewer logged a page shown without its grays: {lines}")
        # Every document of the book is imported, and no style sheet names a
        # family for its text: the viewer treats its body as serif.
        expect(any(line.startswith("book: book.epub: ") and f"{documents} chapters, its body serif; laid out in the "
                   f"serif at {SIZES[1]} px" in line for line in lines),
               f"the viewer did not log the book's chapters and face: {lines[:2]}")

        # Each page that the viewer logged, compared with the tool's.
        expected = [page for page in wanted if page is not None]
        sizes = [SIZES[1]] * shown
        bold_blocks = {0}
        inked = 0
        for at, (page, (chapter, tool), size) in enumerate(zip(said, expected, sizes)):
            what = f"page {at + 1} shown ({page['line']})"
            expect((page["chapter"], page["from"], page["lines"]) == (chapter, tool["from"], tool["lines"]),
                   f"{what} differs from bn-pages' page: chapter {chapter} from {tool['from']}, {tool['lines']} lines")
            ink, glyphs = ink_of(tool, faces, bold_blocks if chapter == 0 else set(), size)
            expect(page["glyphs"] == glyphs, f"{what} does not have the {glyphs} glyphs of its text")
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

        # The first page: the heading is centered, and the justified
        # paragraph reaches the right margin.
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
        expect(len(spread) >= 2, "the justified paragraph is not on the first page")
        for index in spread:
            left, right = reach(index)
            expect(left < MARGIN + 8 and right >= PAGE_WIDTH - MARGIN - 8,
                   f"justified line {index} spans only {left} to {right}")
        # The paragraph with a margin of an em and an indent of an em begins
        # that far in: the reader's limits, at their defaults, leave both
        # unchanged.
        indented = [index for index, line in enumerate(down[0]["text"]) if line["block"] == 2]
        expect(len(indented) >= 2, "the paragraph with a margin is not on the first page")
        expect(reach(indented[0])[0] >= MARGIN + SIZES[1] * 2 and
               MARGIN + SIZES[1] <= reach(indented[1])[0] < MARGIN + SIZES[1] + 8,
               f"the paragraph with a margin begins at {reach(indented[0])[0]} and {reach(indented[1])[0]}")

        expect(any("nothing after chapter 3 to show" in line for line in lines),
               f"the viewer did not log the end of the book: {lines}")
        expect(f"book: menu: End of A Novel of {documents} Chapters & an Epilogue, 2 items, the mark on 1" in lines,
               f"the viewer did not show the end of the book: {lines}")
        expect(not any("could not" in line or "nothing to show" in line for line in lines),
               f"the viewer logged a failure: {lines}")

        # With the lines above and below the page: the first page is laid out
        # in the height that they leave, and the line above it holds the
        # book's title. Each line takes the height of a line of the smaller
        # size and a third of it.
        info = run(bn_font, "info", image)
        line_height = int(re.search(rf"serif +regular +{SIZES[0]} px: .*?line (\d+)", info.stdout.decode()).group(1))
        room = line_height + line_height // 3
        shorter = pages_tool.page_printed(
            run(bn_pages, "forward", bundle, 0, 0, 0, "--fonts", image, "--size", SIZES[1], "--width",
                           TEXT_WIDTH * 4, "--height", TEXT_HEIGHT - 2 * room, "--table", table), "bn-pages, shorter")
        expect(shorter is not None and shorter["lines"] < down[0]["lines"],
               f"bn-pages put no fewer lines on a shorter page: {shorter}")
        for old in work.glob("chrome-*.png"):
            old.unlink()
        # The run opens the book at its start, and the places that the runs
        # above saved are put back afterward, for the runs below.
        kept_places = work / "places-kept"
        shutil.rmtree(kept_places, ignore_errors=True)
        shutil.copytree(places, kept_places)
        shutil.rmtree(places, ignore_errors=True)
        done = run_viewer(app, 3000, work / "card", image, BN_BOOK_JUSTIFY="book", BN_DISPLAY_OUT=work / "chrome",
                          BN_SERIAL_OUT=work / "chrome.bin", BN_BOOK_CHROME="on",
                          BN_ON_BATTERY=1, BN_BATTERY_MA=-38)
        shutil.rmtree(places, ignore_errors=True)
        shutil.copytree(kept_places, places)
        expect(done.returncode == 0, f"the run with the page chrome exited with {done.returncode}: {done.stderr!r}")
        first_shown = pages_said(log_lines(bn_trace, work / "chrome.bin", "book: "))[:1]
        expect(len(first_shown) == 1 and (first_shown[0]["from"], first_shown[0]["lines"]) == ("0+0", shorter["lines"]),
               f"with the page chrome, the first page shown is {first_shown}, not bn-pages' {shorter['lines']} lines")
        shots = sorted(work.glob("chrome-*.png"))
        expect(len(shots) >= 2, f"the run with the page chrome saved {len(shots)} pictures")
        with_chrome = page_of(read_png(shots[1])[1], 3)
        expect(any(with_chrome[y][x] != 0 for y in range(MARGIN, MARGIN + room) for x in range(PAGE_WIDTH)),
               "the line above the page has no ink")
        expect(not any(with_chrome[y][x] != 0 for y in range(MARGIN) for x in range(PAGE_WIDTH)),
               "the line above the page reaches into the margin")

        # The last two character widths on the right belong to the corner
        # labels. Neither of the centered titles can extend into them.
        for top, label in ((MARGIN, "battery"), (PAGE_HEIGHT - MARGIN - line_height, "book percentage")):
            expect(any(with_chrome[y][x] for y in range(top, top + line_height)
                       for x in range(PAGE_WIDTH - MARGIN - SIZES[0], PAGE_WIDTH - MARGIN)),
                   f"no {label} at the right margin")

        # The menu, opened where the book was left: choose the other size
        # (Text, the item after Contents; Size, its second row; the size below;
        # then back up and out), which lays out the page around the place where
        # the page shown began. Check Reading statistics, then choose the book again (Books, the book),
        # which opens it where it was left, at that page.
        menu_buttons = ["confirm", "down", "confirm", "down", "left", "back", "back",
                        "confirm", "up", "up", "up", "confirm", "back", "down", "down", "confirm", "confirm"]
        left_at = small["from"].split("+")
        reopened_small = tool_page("forward", bundle, 0, *left_at, size=SIZES[0])
        menu_wanted = [(down[1], SIZES[1]), (small, SIZES[0]), (reopened_small, SIZES[0])]
        menu_lines: list[str] = []
        for apart in (1500, 5000, 20000):
            presses = ",".join(f"{apart * (step + 1)}:{button}" for step, button in enumerate(menu_buttons))
            done = run_viewer(app, apart * (len(menu_buttons) + 1), work / "card", image, BN_BOOK_JUSTIFY="book",
                              BN_SERIAL_OUT=work / "menu.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the run with the menu exited with {done.returncode}: {done.stderr!r}")
            menu_lines = log_lines(bn_trace, work / "menu.bin", "book: ")
            if len(pages_said(menu_lines)) >= len(menu_wanted):
                break
        said_menu = pages_said(menu_lines)
        expect([(page["chapter"], page["from"], page["lines"]) for page in said_menu] ==
               [(0, tool["from"], tool["lines"]) for tool, _ in menu_wanted],
               f"the run with the menu showed {said_menu}, not {[tool['from'] for tool, _ in menu_wanted]}")
        for page, (tool, size) in zip(said_menu, menu_wanted):
            expect(page["glyphs"] == ink_of(tool, faces, {0}, size)[1],
                   f"{page['line']} does not have the glyphs of its text at {size} px")
        shown_menus = [line for line in menu_lines if line.startswith("book: menu: ")]
        expect(shown_menus[:2] == ["book: menu: Menu, 6 items, the mark on 1", "book: menu: Menu, 6 items, the mark on 2"]
               and [line.rsplit(", ", 1)[1] for line in shown_menus[2:5]] == ["the mark on 1", "the mark on 2",
                                                                              "the mark on 2"]
               and all(line.startswith("book: menu: Text: Serif, ") for line in shown_menus[2:5])
               and shown_menus[3] != shown_menus[4]
               and "book: menu: Reading statistics, 12 items, the mark on 1" in shown_menus,
               f"the viewer showed the menu's lists as {shown_menus}")
        expect(any(f"laid out in the serif at {SIZES[0]} px" in line for line in menu_lines),
               f"the viewer did not log the new size: {menu_lines}")
        expect(menu_lines.count("book: the menu is closed") == 2, f"the menu was not closed twice: {menu_lines}")
        expect(any(line == f"book: where it was left: chapter 1 at {small['from']}" for line in menu_lines),
               f"the viewer did not open the book chosen in the menu where it was left: {menu_lines}")

        # The book's contents, in a copy of the card: the second entry, which
        # points to an id in the first chapter, and then the fourth, which
        # points to the third document. The list opens at the first entry,
        # which points to the first chapter's start. The viewer shows the
        # pages that bn-pages finds for the same entries.
        entries_wanted = [tool_page("contents", bundle, 1, size=SIZES[0]), tool_page("contents", bundle, 3, size=SIZES[0])]
        expect(entries_wanted[0]["from"] != "0+0", "the id is on the first chapter's first page")
        choosing = ["confirm", "confirm", "down", "confirm", "confirm", "confirm", "down", "down", "down", "confirm"]
        contents_lines: list[str] = []
        for apart in (1500, 5000, 20000):
            shutil.rmtree(work / "contents-card", ignore_errors=True)
            shutil.copytree(work / "card", work / "contents-card")
            presses = ",".join(f"{apart * (step + 1)}:{button}" for step, button in enumerate(choosing))
            done = run_viewer(app, apart * (len(choosing) + 1), work / "contents-card", image, BN_BOOK_JUSTIFY="book",
                              BN_SERIAL_OUT=work / "contents.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the run with the contents exited with {done.returncode}: {done.stderr!r}")
            contents_lines = log_lines(bn_trace, work / "contents.bin", "book: ")
            if len(pages_said(contents_lines)) >= 3:
                break
        said_contents = pages_said(contents_lines)
        expect([(page["chapter"], page["from"], page["lines"]) for page in said_contents[1:]] ==
               [(chapter, tool["from"], tool["lines"]) for chapter, tool in zip((0, 2), entries_wanted)],
               f"the run with the contents showed {said_contents}, not {[tool['from'] for tool in entries_wanted]}")
        expect(any(line.startswith("book: menu: Contents, ") and line.endswith(" items, the mark on 1")
                   for line in contents_lines), f"the viewer did not show the contents: {contents_lines}")

        # On the X3, change January to February, set the clock, then read it
        # back through the menu. The simulated clock runs between presses.
        shutil.copytree(work / "card", work / "clock-card")
        clock_buttons = ["confirm", "up", "confirm", "down", "confirm", "down", "confirm", "up", "up", "confirm",
                         "confirm", "down", "confirm"]
        for apart in (1500, 5000, 20000):
            presses = ",".join(f"{apart * (step + 1)}:{button}" for step, button in enumerate(clock_buttons))
            done = run_viewer(app, apart * (len(clock_buttons) + 1), work / "clock-card", image, BN_DEVICE="x3",
                              BN_CLOCK="2028-01-01 09:00:00", BN_SERIAL_OUT=work / "clock.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the clock run exited with {done.returncode}: {done.stderr!r}")
            clock_lines = log_lines(bn_trace, work / "clock.bin", "book: ")
            if "book: clock set" in clock_lines:
                after_set = clock_lines[clock_lines.index("book: clock set") + 1:]
                if "book: menu: Month, 12 items, the mark on 2" in after_set:
                    break
        else:
            raise Failure(f"the X3 did not keep the month set through its menu: {clock_lines}")
        expect(clock_lines.count("book: clock set") == 1, f"the X3 set the clock more than once: {clock_lines}")

        # On a T5, both the right and the middle turn forward. A swipe down
        # opens the menu and Back in the title bar closes it. The run has
        # a copy of the card, so that the page it turns is not where the
        # runs after it find the book left.
        shutil.copytree(work / "card", work / "touch-card")
        touches = [
            "touch/900/500", "touch/100/500", "touch/500/500", "touch/100/500", "drag/500/30/500/400", "touch/990/20"
        ]
        touch_lines: list[str] = []
        for apart in (1500, 5000, 20000):
            presses = ",".join(f"{apart * (step + 1)}:{touch}" for step, touch in enumerate(touches))
            done = run_viewer(app, apart * (len(touches) + 1), work / "touch-card", image, BN_DEVICE="t5",
                              BN_SERIAL_OUT=work / "touch.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the run with touches exited with {done.returncode}: {done.stderr!r}")
            touch_lines = log_lines(bn_trace, work / "touch.bin", "book: ")
            touched = touches_said(touch_lines)
            # A touch before the first page does not count (below).
            if len(touched) == len(touches) and touch_lines.count("book: the menu is closed") == 1:
                break
        expect(touched == ["book: a touch at 900/500 on the page: next", "book: a touch at 100/500 on the page: previous",
                           "book: a touch at 500/500 on the page: next", "book: a touch at 100/500 on the page: previous",
                           "book: a swipe down from 500/30 on the page: menu", "book: a touch at 990/20 in the menu: back"],
               f"the touches on a T5 landed as {touched}")
        expect(any(line.startswith("book: menu: Menu, ") for line in touch_lines),
               f"a swipe down did not open the menu: {touch_lines}")
        # The T5 adds Light, its toggle, Date and time and Sleep to the six standard items.
        expect(any(line.startswith("book: menu: Menu, 10 items, ") for line in touch_lines),
               f"the T5 menu did not list Light, its toggle, Date and time and Sleep: {touch_lines}")
        expect(touch_lines.count("book: the menu is closed") == 1,
               f"a touch on Back did not close the menu: {touch_lines}")

        # Give the T5 a date on battery. The desktop's Up wraps to the last
        # item, Date and time, and a second one reaches Sleep. Wake after the
        # sleep screen and compare the pages.
        for apart in (1500, 5000, 20000):
            presses = (f"{apart}:touch/900/500,{2 * apart}:drag/500/30/500/400,"
                       f"{3 * apart}:up,{3 * apart + 200}:up,{3 * apart + 400}:confirm,{4 * apart}:power:800")
            done = run_viewer(app, 6 * apart, work / "touch-card", image, BN_DEVICE="t5", BN_ON_BATTERY=1,
                              BN_CLOCK="2028-01-01 09:00:00", BN_SERIAL_OUT=work / "menu-sleep.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the T5 sleep run exited with {done.returncode}: {done.stderr!r}")
            lines = log_lines(bn_trace, work / "menu-sleep.bin")
            asleep = [i for i, line in enumerate(lines) if line.startswith("book: asleep, the screen shows ")]
            if asleep and len(pages_said(lines[:asleep[0]])) >= 2 and pages_said(lines[asleep[0]:]):
                break
        expect(any(line.startswith("book: menu: Menu, 11 items, ") for line in lines),
               f"the T5 menu did not add Daily reading with a set clock: {lines}")
        expect(len(asleep) == 1 and lines.count("power: the reader chose Sleep") == 1,
               f"the T5 did not sleep from its menu: {lines}")
        before, after = pages_said(lines[:asleep[0]]), pages_said(lines[asleep[0]:])
        expect(len(before) >= 2 and after and after[0]["from"] == before[-1]["from"] and
               after[0]["chapter"] == before[-1]["chapter"],
               f"the T5 woke at {after[:1]} after sleeping at {before[-1:]}")

        # The hand that wakes the device rests on the glass: three touches while
        # the panel still refreshes, at a real T5's speed, and a finger that
        # stays down until the page is up. None of them turns the page the book
        # was left at. The touch after them does, and so would a button.
        for apart in (4000, 12000, 40000):
            shutil.rmtree(work / "waking-card", ignore_errors=True)
            shutil.copytree(work / "touch-card", work / "waking-card")
            presses = (f"0:touch/900/500:40,100:touch/900/500:40,200:touch/100/500:40,300:touch/900/500:{apart - 1000},"
                       f"{apart}:touch/900/500")
            done = run_viewer(app, 2 * apart, work / "waking-card", image, BN_DEVICE="t5", BN_DISPLAY_SPEED=1,
                              BN_SERIAL_OUT=work / "waking.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the run touched as it wakes exited with {done.returncode}: {done.stderr!r}")
            waking_lines = log_lines(bn_trace, work / "waking.bin", "book: ")
            waking = pages_said(waking_lines)
            if len(waking) >= 2:
                break
        expect(touches_said(waking_lines) == ["book: a touch at 900/500 on the page: next"],
               f"the touches as the device wakes landed as {touches_said(waking_lines)}")
        left = next((line for line in waking_lines if line.startswith("book: where it was left: ")), "")
        expect(len(waking) == 2 and (waking[0]["chapter"], waking[0]["from"]) == (after[-1]["chapter"], after[-1]["from"]),
               f"the run touched as it wakes showed {waking}, with the book left at {after[-1]}: {left!r}")

        # The next run, with nothing pressed, opens the book where it was
        # left, in the size chosen in the menu, which the settings keep.
        again: list[dict] = []
        again_lines: list[str] = []
        for seconds in (2, 8, 30):
            done = run_viewer(app, seconds * 1000, work / "card", image, BN_BOOK_JUSTIFY="book",
                              BN_SERIAL_OUT=work / "again.bin")
            expect(done.returncode == 0, f"the next run exited with {done.returncode}: {done.stderr!r}")
            again_lines = log_lines(bn_trace, work / "again.bin", "book: ")
            again = pages_said(again_lines)
            if again:
                break
        expect(any(line.startswith(f"book: its settings are read: {SIZES[0]} px at 217 ppi, the serif")
                   for line in again_lines),
               f"the next run did not log the settings it read: {again_lines}")
        expect(len(again) == 1 and (again[0]["chapter"], again[0]["from"], again[0]["lines"]) ==
               (0, reopened_small["from"], reopened_small["lines"]) and
               again[0]["glyphs"] == ink_of(reopened_small, faces, {0}, SIZES[0])[1],
               f"the next run showed {again}, not the page where the book was left at {SIZES[0]} px, "
               f"{reopened_small['from']}")

        # Down twice, Power held right after, and Power held again: the run
        # woken from sleep opens the book at the page last shown before it
        # slept.
        slept: list[str] = []
        for apart in (1500, 5000, 20000):
            shutil.rmtree(places, ignore_errors=True)
            presses = f"{apart}:down,{2 * apart}:down,{2 * apart + 50}:power:800,{3 * apart}:power:800"
            done = run_viewer(app, 4 * apart + 600, work / "card", image, BN_BOOK_JUSTIFY="book",
                              BN_SERIAL_OUT=work / "slept.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the run with a sleep exited with {done.returncode}: {done.stderr!r}")
            slept = log_lines(bn_trace, work / "slept.bin", "book: ")
            woken = [at for at, line in enumerate(slept) if line.startswith("book: where it was left: ")]
            if woken and pages_said(slept[woken[0]:]):
                break
        woken = [at for at, line in enumerate(slept) if line.startswith("book: where it was left: ")]
        expect(len(woken) == 1, f"the run woken from sleep did not open the book where it was left: {slept}")
        expect(any(line.startswith("book: asleep, the screen shows ") for line in slept[:woken[0]]),
               f"the viewer did not show a screen as it went to sleep: {slept}")
        before, after = pages_said(slept[:woken[0]]), pages_said(slept[woken[0]:])
        expect(len(before) >= 2 and after and after[0]["from"] == before[-1]["from"] and
               after[0]["chapter"] == before[-1]["chapter"],
               f"the viewer woke at {after[:1]}, not at the last page it showed before the sleep, {before[-1:]}")
        # An X4 shows the first page of each of the two runs with a half refresh.
        panel = [line for line in slept if line.startswith("book: the panel: ")]
        first = [next((line for line in lines if line.startswith("book: the panel: ")), "")
                 for lines in (slept[:woken[0]], slept[woken[0]:])]
        expect(all(", half refresh " in line for line in first) and not any(", full refresh " in line for line in panel),
               f"the first pages before and after the sleep did not have a half refresh: {panel}")

        # Down twice and then nothing, on the battery: the application puts
        # the device to sleep by itself, and the run that Power then starts
        # opens the book at the page last shown before the sleep. On USB
        # power, the same run stays awake.
        def left_alone(apart: int, battery: bool) -> list[str]:
            shutil.rmtree(places, ignore_errors=True)
            presses = f"{apart}:down,{2 * apart}:down,{6 * apart}:power:800"
            power = {"BN_ON_BATTERY": 1} if battery else {}
            done = run_viewer(app, (8 if battery else 5) * apart, work / "card", image, BN_BOOK_JUSTIFY="book",
                              BN_SERIAL_OUT=work / "left.bin", BN_INPUT=presses, BN_BOOK_SLEEP_MS=2 * apart, **power)
            expect(done.returncode == 0, f"the run left alone exited with {done.returncode}: {done.stderr!r}")
            return log_lines(bn_trace, work / "left.bin")

        def woken_at(lines: list[str]) -> list[int]:
            return [at for at, line in enumerate(lines) if line.startswith("book: where it was left: ")]

        left: list[str] = []
        for apart in (1500, 5000, 20000):
            left = left_alone(apart, battery=True)
            if woken_at(left) and pages_said(left[woken_at(left)[0]:]):
                break
        asked = [line for line in left if line.startswith("power: no press or touch for ")]
        expect(len(asked) == 1, f"the application did not put the device to sleep by itself, once: {left}")
        expect(len(woken_at(left)) == 1, f"the run after that sleep did not open the book where it was left: {left}")
        before, after = pages_said(left[:woken_at(left)[0]]), pages_said(left[woken_at(left)[0]:])
        expect(any(line.startswith("book: asleep, the screen shows ") for line in left[:woken_at(left)[0]]),
               f"the viewer did not show a screen as the device went to sleep by itself: {left}")
        expect(len(before) >= 2 and after and after[0]["from"] == before[-1]["from"] and
               after[0]["chapter"] == before[-1]["chapter"],
               f"the viewer woke at {after[:1]}, not at the last page it showed before that sleep, {before[-1:]}")
        powered = left_alone(1500, battery=False)
        expect(pages_said(powered), f"the run on USB power showed no page: {powered}")
        expect(not any(line.startswith(("power: no press or touch for ", "book: asleep")) for line in powered),
               f"the application put the device to sleep by itself on USB power: {powered}")

        # The tour: six pages forward and two back, and the viewer logs when it is done.
        toured = []
        for seconds in (8, 30, 120):
            done = run_viewer(app, seconds * 1000, work / "card", image, BN_BOOK_JUSTIFY="book", BN_BOOK_TOUR=1,
                              BN_DISPLAY_SPEED=20, BN_SERIAL_OUT=work / "tour.bin")
            expect(done.returncode == 0, f"the tour exited with {done.returncode}: {done.stderr!r}")
            toured = log_lines(bn_trace, work / "tour.bin", "book: ")
            if any(line == "book: the tour is done." for line in toured):
                break
        expect(toured and toured[-1] == "book: the tour is done.", f"the tour did not finish: {toured[-3:]}")
        expect(len(pages_said(toured)) == 8, f"the tour showed {len(pages_said(toured))} pages")

        # An image that does not exist.
        done = run_viewer(app, 100, work / "card", work / "no-such-image.bnfn")
        expect(done.returncode == 2 and b"BN_BOOK: cannot read" in done.stderr,
               f"a missing fonts image: {done.returncode} {done.stderr!r}")
        # A margin that is not a number.
        done = run_viewer(app, 100, work / "card", image, BN_BOOK_MARGIN="wide")
        expect(done.returncode == 2 and b"BN_BOOK_MARGIN: wide is not a number of pixels" in done.stderr,
               f"a margin that is not a number: {done.returncode} {done.stderr!r}")
        # A time before sleep that is not a number.
        done = run_viewer(app, 100, work / "card", image, BN_BOOK_SLEEP_MS="soon")
        expect(done.returncode == 2 and b"BN_BOOK_SLEEP_MS: soon is not a number of milliseconds" in done.stderr,
               f"a time before sleep that is not a number: {done.returncode} {done.stderr!r}")

        check_picture(app, bn_bundle, bn_trace, image, work, False)
        check_picture(app, bn_bundle, bn_trace, image, work, True)
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"book viewer: {shown} pages shown, which match bn-pages' and their text's ink ({inked} in all); "
          f"a tour of {len(pages_said(toured))} pages; a picture shown from its EPUB and from the cache")
    return 0


if __name__ == "__main__":
    sys.exit(main())
