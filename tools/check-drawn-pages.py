#!/usr/bin/env python3
"""Draws a handful of pages of the books of corpus/, a page of a text written for it, and the reader's screens, as a
device draws them, and compares them with the baseline.

bn-pages --image draws each page with the book viewer's own code, and
bn-pages screen each of the reader's screens, such as the lists of its
menu, in fonts images that the script builds from the fonts that the build
downloads for its tests. The script compares what bn-pages reports with what
tests/drawn-pages/ stores for the page or the screen: a page's lines, the
line that describes the image, with a checksum of its pixels, and every
glyph that bn-pages places, with its position, its face and its
character. For a screen it stores a line for each piece of text and each
rectangle instead of the glyphs, and one for each area where a tap does
something. A line that differs means that bn-pages draws the page
differently. The run then reports which page differs and how, saves that
page's image and what bn-pages printed about it in a separate folder, and
exits with 1.

With --rewrite, it writes the baseline instead, from what bn-pages reports.

usage: tools/check-drawn-pages.py [--rewrite] [--tools BUILD] [--pages BN_PAGES] [--bundle BN_BUNDLE]
                                  [--font BN_FONT] [--noto FOLDER] [--courier FOLDER] [--table TABLE]
                                  [--work DIR]

BUILD is the build folder that holds the tools, the fonts and the
hyphenation table (default: build/host-release if it has bn-pages, or else
build/host). The other options name each of these separately: the three
tools; the folders where the build downloads Noto and Courier Prime for
its tests; and the American English hyphenation table, which bn-hyphen
generates. DIR is the folder in which the script creates the bundles, the
fonts image and the pages; the script empties it first (default: a
temporary folder, which the script keeps if a page differs).

Exits with 0 if every page matches the baseline, 1 if any page differs or
a tool failed, and 2 if the script cannot start.
"""

from __future__ import annotations

import argparse
import difflib
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parent.parent
CORPUS = REPOSITORY / "corpus"
BASELINE = REPOSITORY / "tests" / "drawn-pages"
REWRITE = "tools/check-drawn-pages.py --rewrite"
# The folder in the work folder where the script keeps the pages that
# differ.
DIFFERING = "differing"
# How long a tool may take, in seconds, before the script abandons the run.
LIMIT = 300
# The most differing lines that the script shows for a page.
MOST_SHOWN = 30
# How many screens the script draws at once.
AT_ONCE = 4


@dataclass(frozen=True)
class Page:
    name: str  # Its file in the baseline, without .txt.
    book: str  # Its book's path under corpus/, or the name of a chapter in the baseline's folder.
    chapter: int
    place: tuple[str, ...]  # How bn-pages reaches the page: the command and the place in the chapter.
    device: str
    margin: int
    justify: str
    size: int


# The pages, each chosen for something the others have less of.
PAGES = (
    # A picture, a heading, italic, and words broken at the end of a line.
    Page("rackham-picture", "gutenberg/pg28885-images-3.epub", 2, ("page", "start"), "x4", 8, "ragged", 30),
    # A drop cap beside two lines, filled from its outline; German, in
    # justified lines.
    Page("kafka-dropped-capital", "gutenberg/pg22367-images-3.epub", 1, ("page", "block", "16"), "x4", 8,
         "justified", 30),
    # Centered lines, in italic.
    Page("hamlet-persons", "standard-ebooks/william-shakespeare_hamlet.epub", 2, ("page", "start"), "x4", 8,
         "ragged", 30),
    # A table's rows, with their cells laid out side by side.
    Page("hamlet-table", "standard-ebooks/william-shakespeare_hamlet.epub", 4, ("page", "block", "40"), "x4", 8,
         "ragged", 30),
    # Cyrillic in a heading, and a line under a link, on the X3's panel with
    # a wider margin, in justified lines.
    Page("pushkin-x3", "gutenberg/pg5316-images-3.epub", 1, ("page", "start"), "x3", 24, "justified", 30),
    # A drawing: an SVG file, larger than the drawing maker renders in memory.
    Page("austen-title-page", "standard-ebooks/jane-austen_pride-and-prejudice_advanced.epub", 0, ("page", "start"),
         "x4", 8, "ragged", 30),
    # A chapter's last page, filled up from its end, at the smallest size.
    Page("alice-last-page", "gutenberg/pg11-images-3.epub", 2, ("back", "end"), "x4", 8, "ragged", 22),
    # Combining marks that Unicode composes with no letter: above, below and
    # through letters, two on one, over two, and in italic. The books have
    # hardly any, so this page's text was written for it.
    Page("marks", "marks.xhtml", 0, ("page", "start"), "x4", 8, "justified", 30),
)

# The files of the book that the script makes of a chapter in the baseline's
# folder, besides the chapter.
CONTAINER = """<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>
<rootfile full-path="book.opf" media-type="application/oebps-package+xml"/>
</rootfiles></container>
"""
PACKAGE = """<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">{name}</dc:identifier>
<dc:title>{name}</dc:title><dc:language>en</dc:language></metadata>
<manifest><item id="chapter" href="{name}" media-type="application/xhtml+xml"/></manifest>
<spine><itemref idref="chapter"/></spine></package>
"""


@dataclass(frozen=True)
class Screen:
    name: str  # As bn-pages names it. Its file in the baseline is named screen-, this and the device.
    device: str
    margin: int
    size: int
    justify: str | None = None  # For a screen that shows the alignment that the reader chose.


# A device for each way that the reader's screens differ, with a margin. The
# X4 and the X3 have a row of buttons below the page, so their screens have a
# strip that says what each button does. The others have a touch panel, so
# theirs have Back, a foot to tap, and buttons beside a slider. The Metalio
# E-Ink 4's page is as narrow as the X4's, the A4's has rounded corners, and
# the X3 has a margin wider than the space that the drawer leaves beside a row
# with the others'. The A4 Lite is left out: its page is the A4's.
DEVICES = (("x4", 8), ("x3", 24), ("t5", 8), ("a4", 8), ("metalio4", 8))


def on_each(name: str, size: int, justify: str | None = None) -> tuple[Screen, ...]:
    return tuple(Screen(name, device, margin, size, justify) for device, margin in DEVICES)


# The reader's screens. The first ones have every part that the drawer draws
# but prose, in every state, on each of those devices. The others are the book
# viewer's menu and the library, for what they have on them: a license text,
# which is prose, on each device, and most of the others on one.
SCREENS = (
    # The first page of two, a page with every kind of row in a longer list, a
    # list that just fills its one page, and the last page of one with a row
    # more.
    *on_each("list-first", 30),
    *on_each("list-middle", 30),
    *on_each("list-full", 30),
    *on_each("list-last", 30),
    *on_each("list-group", 30),
    # A list in groups under tabs, with a title bar and a foot; and one under
    # tabs alone, with the last tab shown.
    *on_each("tabs-list", 30),
    *on_each("tabs-only", 30),
    # Sliders, an option and a sample of text.
    *on_each("controls", 30, "justified"),
    *on_each("note", 38),
    *on_each("page-chrome", 30),
    *on_each("sleep-caption", 30),
    *on_each("sleep-band", 22),
    *on_each("battery-band", 38),
    Screen("menu", "x4", 8, 30, "ragged"),
    Screen("menu-contents", "x4", 8, 30),
    Screen("menu-text", "x4", 8, 30, "justified"),
    Screen("menu-clock", "x3", 24, 30),
    Screen("menu-statistics", "x4", 8, 30, "ragged"),
    Screen("menu-daily", "x3", 8, 30, "ragged"),
    Screen("menu-history", "x3", 8, 30, "ragged"),
    Screen("menu-lifetime", "x4", 8, 30, "ragged"),
    Screen("menu-streaks", "x3", 8, 30, "ragged"),
    Screen("menu-reset", "x4", 8, 30, "ragged"),
    # A license text, which the menu draws as prose: its first page, in the
    # room that each device has for its lines, and its last, which the text
    # does not fill.
    *on_each("menu-license", 30),
    Screen("menu-license-last", "x4", 8, 30),
    # The page at the end of a book.
    *on_each("menu-end", 30),
    # The library, with the row of the open book, and with the mark on its tabs.
    *on_each("menu-books", 34),
    Screen("menu-books-tabs", "x4", 8, 34),
    # And a card without books, and the settings beside the library.
    *on_each("menu-no-books", 34),
    *on_each("menu-settings", 34),
    Screen("menu-library-stats", "x4", 8, 30),
    Screen("menu-library-stats", "t5", 8, 30),
    Screen("menu-light", "t5", 8, 30),
)

# The fonts image that bn-pages draws the pages in: the sizes of the
# reader's ladder, and the faces of the fonts that the build downloads for
# its tests, with Noto Sans as the serif's regular.
PRESET = """sizes 22 26 30 34 38
outlines capitals
serif regular {noto}/NotoSans-Regular.ttf
serif italic {noto}/NotoSerif-Italic.ttf
mono regular {courier}/CourierPrime-Regular.ttf
mono bold {courier}/CourierPrime-Bold.ttf
"""

# And the one that it draws the screens in: a sans, regular, bold and italic, for a
# screen's own text, and a serif for what a screen shows as a book's page has
# it. The tests' fonts have no bold or italic sans and no regular serif, so
# Courier Prime's bold and Noto Serif's italic stand in for them.
SCREENS_PRESET = """sizes 22 26 30 34 38
serif regular {noto}/NotoSerif-Italic.ttf
sans regular {noto}/NotoSans-Regular.ttf
sans bold {courier}/CourierPrime-Bold.ttf
sans italic {noto}/NotoSerif-Italic.ttf
"""


class Failure(Exception):
    pass


def built(given: str | None, builds: list[Path], part: str, program: bool = True) -> Path | None:
    if given:
        return Path(given).resolve()
    for folder in builds:
        found = folder / (part + (".exe" if program and os.name == "nt" else ""))
        if found.exists():
            return found.resolve()
    return None


def run(work: Path, *arguments: object) -> list[str]:
    """Runs a tool in the work folder, and returns the lines it printed."""
    done = subprocess.run([str(argument) for argument in arguments], cwd=work, capture_output=True, timeout=LIMIT,
                          check=False)
    if done.returncode != 0:
        raise Failure(f"{Path(str(arguments[0])).name} {' '.join(str(a) for a in arguments[1:])} exited with "
                      f"{done.returncode}: {done.stderr.decode('utf-8', 'replace')[-400:]!r}")
    return done.stdout.decode("utf-8", "replace").splitlines()


def fetch_book(book: str, epub: Path) -> None:
    """Copies a book of corpus/ to `epub`, or makes a book there of a chapter in the baseline's folder."""
    if not book.endswith(".xhtml"):
        shutil.copyfile(CORPUS / book, epub)
        return
    with zipfile.ZipFile(epub, "w") as made:
        made.writestr("mimetype", "application/epub+zip")
        made.writestr("META-INF/container.xml", CONTAINER)
        made.writestr("book.opf", PACKAGE.format(name=book))
        made.writestr(book, (BASELINE / book).read_bytes())


def stem(page: Page) -> str:
    return Path(page.book).stem


def heading(page: Page) -> str:
    """The first line of a page's file: its book, and the arguments that bn-pages draws it with."""
    return (f"{page.book}: {page.place[0]} {page.chapter} {' '.join(page.place[1:])} --device {page.device} "
            f"--margin {page.margin} --justify {page.justify} --size {page.size}")


def draw_screen(tools: dict[str, Path], work: Path, screen: Screen) -> tuple[str, list[str]]:
    name = f"screen-{screen.name}-{screen.device}"
    where = ["--device", screen.device, "--margin", str(screen.margin), "--size", str(screen.size)]
    where += ["--justify", screen.justify] if screen.justify else []
    said = run(work, tools["pages"], "screen", screen.name, "--fonts", "screens.bnfn", "--table", tools["table"],
               *where, "--image", f"{name}.png", "--parts")
    return name, [f"screen {screen.name} {' '.join(where)}", *said]


def draw(tools: dict[str, Path], work: Path) -> dict[str, list[str]]:
    """Each page's and each screen's lines, as bn-pages draws it now."""
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    for name, preset in (("pages", PRESET), ("screens", SCREENS_PRESET)):
        (work / f"{name}.preset").write_text(preset.format(noto=tools["noto"].as_posix(),
                                                           courier=tools["courier"].as_posix()), encoding="utf-8")
        run(work, tools["font"], "build", f"{name}.preset", "--out", f"{name}.bnfn")
    # Each book's bundle, with the chapters that hold its pages imported,
    # and its EPUB beside it, where bn-pages finds its pictures.
    chapters: dict[str, set[int]] = {}
    for page in PAGES:
        chapters.setdefault(page.book, set()).add(page.chapter)
    for book, numbers in chapters.items():
        name = Path(book).stem
        fetch_book(book, work / f"{name}.epub")
        run(work, tools["bundle"], "make", f"{name}.epub", f"{name}.bundle")
        for number in sorted(numbers):
            run(work, tools["bundle"], "import", f"{name}.epub", f"{name}.bundle", number)
    drawn: dict[str, list[str]] = {}
    for page in PAGES:
        said = run(work, tools["pages"], page.place[0], f"{stem(page)}.bundle", page.chapter, *page.place[1:],
                   "--fonts", "pages.bnfn", "--table", tools["table"], "--device", page.device, "--margin",
                   page.margin, "--justify", page.justify, "--size", page.size, "--image", f"{page.name}.png",
                   "--glyphs")
        drawn[page.name] = [heading(page), *said]
    with ThreadPoolExecutor(AT_ONCE) as pool:
        drawn.update(pool.map(lambda screen: draw_screen(tools, work, screen), SCREENS))
    return drawn


def baseline_files() -> list[str]:
    return sorted(path.stem for path in BASELINE.glob("*.txt")) if BASELINE.is_dir() else []


def differences(expected: list[str], got: list[str]) -> list[str]:
    """The lines that differ, as in a unified diff, but with each removed line followed by the line that replaces
    it, so that the output shows a glyph that moved at both its old and its new position."""
    lines: list[str] = []
    matcher = difflib.SequenceMatcher(a=expected, b=got, autojunk=False)
    for tag, first, last, new_first, new_last in matcher.get_opcodes():
        if tag == "equal":
            continue
        lines.append(f"@@ -{first + 1},{last - first} +{new_first + 1},{new_last - new_first} @@")
        old, new = expected[first:last], got[new_first:new_last]
        for k in range(max(len(old), len(new))):
            lines += [f"-{old[k]}"] if k < len(old) else []
            lines += [f"+{new[k]}"] if k < len(new) else []
    return lines


def compare(drawn: dict[str, list[str]], work: Path) -> int:
    """Compares each page with its baseline, reports how each differing page differs, and keeps those pages.

    Returns 0 if no page differs.
    """
    differing = 0
    baseline = BASELINE.relative_to(REPOSITORY).as_posix()
    for name, got in drawn.items():
        file = BASELINE / f"{name}.txt"
        expected = file.read_text(encoding="utf-8").splitlines() if file.is_file() else []
        if expected == got:
            continue
        differing += 1
        kept = work / DIFFERING
        kept.mkdir(exist_ok=True)
        shutil.copyfile(work / f"{name}.png", kept / f"{name}.png")
        (kept / f"{name}.txt").write_text("\n".join(got) + "\n", encoding="utf-8", newline="\n")
        lines = differences(expected, got)
        print(f"{name}: the page differs from the baseline ({baseline}/{name}.txt): - marks a line of the baseline, "
              "+ a line that bn-pages prints now.")
        for line in lines[:MOST_SHOWN]:
            print(line)
        if len(lines) > MOST_SHOWN:
            print(f"... and {len(lines) - MOST_SHOWN} more lines")
        print(f"Saved in {kept}: {name}.png, the page as bn-pages draws it now, and {name}.txt, what bn-pages "
              "printed.")
    stray = sorted(set(baseline_files()) - set(drawn))
    for name in stray:
        print(f"{baseline}/{name}.txt is not a page or a screen that the script draws")
    if differing or stray:
        print(f"If the change is meant to draw them this way, rewrite the baseline in the same change: {REWRITE}")
        return 1
    print(f"{len(PAGES)} pages and {len(SCREENS)} screens, every one matches the baseline")
    return 0


def rewrite(drawn: dict[str, list[str]]) -> None:
    BASELINE.mkdir(parents=True, exist_ok=True)
    for name in set(baseline_files()) - set(drawn):
        (BASELINE / f"{name}.txt").unlink()
    for name, got in drawn.items():
        (BASELINE / f"{name}.txt").write_text("\n".join(got) + "\n", encoding="utf-8", newline="\n")
    print(f"{BASELINE.relative_to(REPOSITORY).as_posix()}: {len(PAGES)} pages and {len(SCREENS)} screens written")


def main() -> int:
    parser = argparse.ArgumentParser(usage=__doc__, add_help=False)
    parser.add_argument("--rewrite", action="store_true")
    for option in ("--tools", "--pages", "--bundle", "--font", "--noto", "--courier", "--table", "--work"):
        parser.add_argument(option)
    options = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    sys.stderr.reconfigure(encoding="utf-8", newline="\n")
    builds = [Path(options.tools)] if options.tools else [
        folder for folder in (REPOSITORY / "build" / "host-release", REPOSITORY / "build" / "host")
        if built(None, [folder], "tools/pages/bn-pages")] or [REPOSITORY / "build" / "host"]
    tools = {
        "pages": built(options.pages, builds, "tools/pages/bn-pages"),
        "bundle": built(options.bundle, builds, "tools/bundle/bn-bundle"),
        "font": built(options.font, builds, "tools/font/bn-font"),
        "noto": built(options.noto, builds, "_deps/fonts/noto", program=False),
        "courier": built(options.courier, builds, "_deps/courier-prime", program=False),
        "table": built(options.table, builds, "parts/third_party/hyph-en-us/american_english.bnhy", program=False),
    }
    missing = [what for what, path in tools.items() if path is None]
    if missing:
        print(f"check-drawn-pages: {builds[0]} does not have {', '.join(missing)}; build it with its tests: "
              "cmake --build --preset host-release", file=sys.stderr)
        return 2

    work = Path(options.work).resolve() if options.work else Path(tempfile.mkdtemp(prefix="bn-check-drawn-pages-"))
    try:
        drawn = draw(tools, work)
        if options.rewrite:
            rewrite(drawn)
            ended = 0
        else:
            ended = compare(drawn, work)
    except (Failure, subprocess.TimeoutExpired) as failure:
        print(f"FAILED: {failure}")
        ended = 1
    if not options.work and ended == 0:
        shutil.rmtree(work, ignore_errors=True)
    elif not options.work:
        print(f"The pages are in {work}")
    return ended


if __name__ == "__main__":
    sys.exit(main())
