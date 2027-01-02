#!/usr/bin/env python3
"""Draws a few pages and the reader's own screens as a device draws them, and compares them with the baseline.

bn-pages draws them with the firmware's own code, in fonts images that the
script builds from the fonts that the build downloads for its tests. The
script compares the output of bn-pages with the files in tests/drawn-pages/:
the position of each glyph, or of each part of a screen, and a checksum of
the pixels. It saves each page that differs, with its image, in a separate
folder.

--rewrite writes the baseline instead.

docs/drawn-pages.md lists the pages and the screens, and describes the
baseline.

usage: tools/check-drawn-pages.py [--rewrite] [--tools BUILD] [--pages BN_PAGES] [--bundle BN_BUNDLE]
                                  [--font BN_FONT] [--noto FOLDER] [--courier FOLDER] [--table TABLE]
                                  [--work DIR]

BUILD is the build folder that holds the tools, the fonts, and the
hyphenation table (default: build/host-release if it has bn-pages, or else
build/host). The other options name each of these separately: the three
tools; the folders where the build downloads Noto and Courier Prime for
its tests; and the American English hyphenation table, which bn-hyphen
generates. DIR is the folder in which the script creates the bundles, the
fonts images, and the pages; the script empties it first (default: a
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
# The folder inside the work folder for the pages that differ.
DIFFERING = "differing"
# How long a tool may run, in seconds, before the script stops the run.
LIMIT = 300
# The most lines that the script prints for a page that differs.
MOST_SHOWN = 30
# How many screens the script draws at once.
AT_ONCE = 4


@dataclass(frozen=True)
class Page:
    name: str  # Its file in the baseline, without .txt.
    book: str  # Its book's path under corpus/, or the name of a chapter in the baseline's folder.
    chapter: int
    place: tuple[str, ...]  # The command of bn-pages, and the place in the chapter.
    device: str
    margin: int
    justify: str
    size: int


# The pages. Each shows something that the others do not.
PAGES = (
    # A picture used as a drop cap, a heading, italic, and hyphenated words.
    Page("rackham-picture", "gutenberg/pg28885-images-3.epub", 2, ("page", "start"), "x4", 8, "ragged", 30),
    # A drop cap beside two lines, filled from its outline, and German text in
    # justified lines.
    Page("kafka-dropped-capital", "gutenberg/pg22367-images-3.epub", 1, ("page", "block", "16"), "x4", 8,
         "justified", 30),
    # Centered lines in italic.
    Page("hamlet-persons", "standard-ebooks/william-shakespeare_hamlet.epub", 2, ("page", "start"), "x4", 8,
         "ragged", 30),
    # The rows of a table, with their cells side by side.
    Page("hamlet-table", "standard-ebooks/william-shakespeare_hamlet.epub", 4, ("page", "block", "40"), "x4", 8,
         "ragged", 30),
    # Cyrillic in a heading, and a line under a link, on the X3 with a wider
    # margin.
    Page("pushkin-x3", "gutenberg/pg5316-images-3.epub", 1, ("page", "start"), "x3", 24, "justified", 30),
    # A drawing that is too large for the drawing maker to render in memory
    # whole.
    Page("austen-title-page", "standard-ebooks/jane-austen_pride-and-prejudice_advanced.epub", 0, ("page", "start"),
         "x4", 8, "ragged", 30),
    # The last page of a chapter, laid out backward from the end, at the
    # smallest size.
    Page("alice-last-page", "gutenberg/pg11-images-3.epub", 2, ("back", "end"), "x4", 8, "ragged", 22),
    # Combining marks above, below, and through letters, two on one letter, one
    # over two letters, in italic, and on drop caps. The books contain few such
    # marks, so this page has its own text.
    Page("marks", "marks.xhtml", 0, ("page", "start"), "x4", 8, "justified", 30),
)

# The other files of the book that the script makes from a chapter in the
# baseline's folder.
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
    name: str  # The name that bn-pages has for it. Its file in the baseline is screen-NAME-DEVICE.txt.
    device: str
    margin: int
    size: int
    justify: str | None = None  # The alignment, for a screen that shows it.


# The devices on which the script draws most screens, each with a margin. They
# cover the ways in which screens differ. The X4 and the X3 have a row of
# buttons below the page, so a strip on the screen names what each does. The
# others have a touch panel, so their screens have Back, a foot to tap, and
# buttons beside a slider. The Metalio E-Ink 4's page is as narrow as the
# X4's, and the A4's has rounded corners. The X3's margin is wider than the
# space that the drawer leaves beside a row at the margin of the others. The
# A4 Lite has the A4's page, so it is not here.
DEVICES = (("x4", 8), ("x3", 24), ("t5", 8), ("a4", 8), ("metalio4", 8))


def on_each(name: str, size: int, justify: str | None = None) -> tuple[Screen, ...]:
    return tuple(Screen(name, device, margin, size, justify) for device, margin in DEVICES)


# The reader's screens. The ones before "menu" have made-up content that shows
# many parts of the menu drawer in several states, and all of them except
# "list-long" are on each device. The others are the real menu of the book
# viewer, and the library with its tabs. docs/drawn-pages.md lists what each
# screen shows, and the parts that the made-up screens do not show.
SCREENS = (
    # The first page of two, a page with rows of several kinds in a longer list,
    # a list that exactly fills its one page, and the last page of a list with
    # one more row.
    *on_each("list-first", 30),
    *on_each("list-middle", 30),
    *on_each("list-full", 30),
    *on_each("list-last", 30),
    *on_each("list-group", 30),
    # Two lists in groups under tabs. The first has a title bar and a foot. The
    # second has neither, and shows the last tab.
    *on_each("tabs-list", 30),
    *on_each("tabs-only", 30),
    # Sliders, an option, and a sample of text.
    *on_each("controls", 30, "justified"),
    *on_each("note", 38),
    *on_each("page-chrome", 30),
    *on_each("sleep-caption", 30),
    *on_each("sleep-band", 22),
    *on_each("battery-band", 38),
    # The foot of a list in which a held button skips pages. Only these devices
    # have a row of buttons, which the foot describes.
    Screen("list-long", "x4", 8, 30),
    Screen("list-long", "x3", 24, 30),
    Screen("menu", "x4", 8, 30, "ragged"),
    Screen("menu", "t5", 8, 30, "ragged"),
    Screen("menu-contents", "x4", 8, 30),
    Screen("menu-text", "x4", 8, 30, "justified"),
    Screen("menu-clock", "x3", 24, 30),
    Screen("menu-statistics", "x4", 8, 30, "ragged"),
    Screen("menu-daily", "x3", 8, 30, "ragged"),
    Screen("menu-history", "x3", 8, 30, "ragged"),
    Screen("menu-lifetime", "x4", 8, 30, "ragged"),
    Screen("menu-streaks", "x3", 8, 30, "ragged"),
    Screen("menu-reset", "x4", 8, 30, "ragged"),
    # A license text, which the menu draws as prose: its first page, whose lines
    # depend on the size of the device's page, and its last, which the text does
    # not fill.
    *on_each("menu-license", 30),
    Screen("menu-license-last", "x4", 8, 30),
    # The page at the end of a book.
    *on_each("menu-end", 30),
    # The library, with the mark on the open book and with the mark on the tabs.
    *on_each("menu-books", 34),
    Screen("menu-books-tabs", "x4", 8, 34),
    # The library on a card without books, and the library's other tabs.
    *on_each("menu-no-books", 34),
    *on_each("menu-settings", 34),
    Screen("menu-library-stats", "x4", 8, 30),
    Screen("menu-library-stats", "t5", 8, 30),
    Screen("menu-light", "t5", 8, 30),
)

# The preset of the fonts image for the pages: the reading sizes, and the
# fonts that the build downloads for its tests. Noto Sans is the regular serif.
PRESET = """sizes 22 26 30 34 38
outlines capitals
serif regular {noto}/NotoSans-Regular.ttf
serif italic {noto}/NotoSerif-Italic.ttf
mono regular {courier}/CourierPrime-Regular.ttf
mono bold {courier}/CourierPrime-Bold.ttf
"""

# The preset of the fonts image for the screens: a sans for a screen's own
# text, and a serif for text that looks as it does on a page of a book. The
# tests' fonts include no bold or italic sans, so the preset uses Courier Prime
# Bold and Noto Serif Italic. Noto Serif Italic is also the regular serif.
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
    """Runs a tool in the work folder, and returns the lines it printed. Raises Failure if the tool fails."""
    done = subprocess.run([str(argument) for argument in arguments], cwd=work, capture_output=True, timeout=LIMIT,
                          check=False)
    if done.returncode != 0:
        raise Failure(f"{Path(str(arguments[0])).name} {' '.join(str(a) for a in arguments[1:])} exited with "
                      f"{done.returncode}: {done.stderr.decode('utf-8', 'replace')[-400:]!r}")
    return done.stdout.decode("utf-8", "replace").splitlines()


def fetch_book(book: str, epub: Path) -> None:
    """Copies a book of corpus/ to `epub`, or makes a book there from a chapter in the baseline's folder."""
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
    """Returns the first line of a page's file: its book, and the arguments of bn-pages."""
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
    """Draws every page and screen in the folder `work`. Returns the lines of each file, by its name."""
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    for name, preset in (("pages", PRESET), ("screens", SCREENS_PRESET)):
        (work / f"{name}.preset").write_text(preset.format(noto=tools["noto"].as_posix(),
                                                           courier=tools["courier"].as_posix()), encoding="utf-8")
        run(work, tools["font"], "build", f"{name}.preset", "--out", f"{name}.bnfn")
    # Make each book's bundle, and import the chapters of its pages. bn-pages
    # reads the pictures from the EPUB beside the bundle.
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
    """Returns the lines that differ, in the form of a unified diff. The line that replaces a removed line follows
    it directly, so the old and the new position of a glyph are next to each other."""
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
    """Compares each page and screen with its baseline, prints the differences, and saves each that differs.

    Returns 0 if none differs and the baseline has no other file, and 1 otherwise.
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
