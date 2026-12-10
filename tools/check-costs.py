#!/usr/bin/env python3
"""Compares the cost of importing the books of corpus/ and laying them out in pages with the baseline.

The desktop application runs two device checks over a folder that stands
in for the card and holds the books of corpus/. First the import check
(reader/import_check.h) builds each book's bundle and imports every chapter
into it. Then the pages check (reader/pages_check.h) lays out the chapters
of those bundles in pages, in each way that a reader can reach a page. The
checks are the device's own code, and the application runs it as the
device runs it, so what the checks count is what a device counts. Of the
figures that the checks report about each book, this script keeps those
that are exact and the same in every build (reads and writes of the card,
steps, blocks set, heads read, characters set and the like, the pages and
their checksums). It leaves out times, and the memory figures that depend
on the size of a pointer or on a sanitizer. The script compares the lines
it keeps with the baseline, tests/corpus-costs.txt: a line that differs is
a cost that moved, and the run reports which lines differ and exits with 1.

With --rewrite, it writes the baseline instead, from what the checks report.

With --few, it puts only the eight books named in FEW on the card, and
compares their lines with those books' lines in the baseline. CTest passes
--few in a build with sanitizers, which imports books more than ten times
slower than the optimized build and lays out pages more than fifteen times
slower: the optimized build checks every book in seconds, and the other
build would take minutes.

Each line of the baseline begins with the book's path under corpus/. The
books are sorted by path, each book's lines are in the order in which the
checks report them, and an empty line separates two books, so that two
changes that move different books' counts merge without a conflict.

usage: tools/check-costs.py [--rewrite | --few] [--tools BUILD] [--app APP] [--trace BN_TRACE] [--work DIR]

BUILD is the build folder that holds the desktop application and bn-trace
(default: build/host-release if it has them, or else build/host). --app and
--trace name each of the two separately. DIR is the folder in which the
script creates the card and the captures; the script empties it first
(default: a temporary folder).

Exits with 0 if every line matches the baseline, 1 if any line differs or
a check failed, and 2 if the script cannot start.
"""

from __future__ import annotations

import argparse
import difflib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPOSITORY = Path(__file__).resolve().parent.parent
CORPUS = REPOSITORY / "corpus"
BASELINE = REPOSITORY / "tests" / "corpus-costs.txt"
REWRITE = "tools/check-costs.py --rewrite"

# The books that --few uses, each chosen for something the others have less
# of.
FEW = (
    "gutenberg/pg11-images-3.epub",  # A small plain novel.
    "gutenberg/pg22367-images-3.epub",  # German, in one long document, with a drop cap.
    "gutenberg/pg28885-images-3.epub",  # Pictures, JPEG and PNG.
    "gutenberg/pg5316-images-3.epub",  # Cyrillic.
    "idpf-epub3-samples/israelsailing.epub",  # Hebrew, from right to left.
    "idpf-epub3-samples/regime-anticancer-arabic.epub",  # Arabic, from right to left.
    "idpf-epub3-samples/svg-in-spine.epub",  # No chapter of text: its pages are drawings.
    "standard-ebooks/william-shakespeare_hamlet.epub",  # A play: many short blocks.
)
# How long a check may take, in seconds, before the script abandons the run.
LIMIT = 900
# The most differing lines that the script shows when the run fails.
MOST_SHOWN = 60


class Failure(Exception):
    pass


def tool(given: str | None, build: str | None, part: str, name: str) -> Path | None:
    if given:
        return Path(given).resolve()
    builds = [Path(build)] if build else [REPOSITORY / "build" / "host-release", REPOSITORY / "build" / "host"]
    for folder in builds:
        found = folder / part / (name + (".exe" if os.name == "nt" else ""))
        if found.is_file():
            return found.resolve()
    return None


def run_check(app: Path, trace: Path, card: Path, capture: Path, variable: str, last: str,
              more: dict[str, str]) -> list[str]:
    """Runs one check in the desktop application until it logs its last line, and returns the lines it logged."""
    capture.unlink(missing_ok=True)
    # The turns run back to back: nothing that the checks count depends on
    # how long the loop waits between turns.
    environment = dict(os.environ, BN_SERIAL_OUT=str(capture), BN_STORAGE=str(card), BN_DISPLAY_SPEED="20",
                       BN_TURN_PAUSE_MS="0", **more)
    for other in ("BN_STORAGE_CHECK", "BN_BOOK_CHECK", "BN_BOOK_CHECK_BRIEF", "BN_LAYOUT_CHECK", "BN_PAGES_CHECK",
                  "BN_IMPORT_CHECK", "BN_IMPORT_CHECK_FOLDER", "BN_DRAWINGS", "BN_TEXT", "BN_BOOK", "BN_POWER_CHECK",
                  "BN_INPUT"):
        if other not in more:
            environment.pop(other, None)
    environment[variable] = "1"
    application = subprocess.Popen([str(app), "--run-ms", str(LIMIT * 1000)], env=environment,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    began = time.monotonic()
    said_its_last = False
    try:
        while application.poll() is None and time.monotonic() - began < LIMIT + 30:
            if capture.exists() and last.encode() in capture.read_bytes():
                said_its_last = True
                break
            time.sleep(0.1)
    finally:
        if application.poll() is None:
            application.terminate()
        errors = application.communicate()[1]
    if not said_its_last:
        raise Failure(f"{variable}: the check had not logged its last line after {time.monotonic() - began:.0f} s; "
                      f"the application exited with {application.returncode}: {errors[-400:]!r}")
    decoded = subprocess.run([str(trace), str(capture)], capture_output=True, check=False)
    if decoded.returncode != 0:
        raise Failure(f"bn-trace exited with {decoded.returncode}: {decoded.stderr[-400:]!r}")
    lines = []
    for line in decoded.stdout.decode("utf-8", "replace").splitlines():
        match = re.match(r"\[\s*[\d.]+\] log  (.*)$", line)
        if match:
            lines.append(match.group(1))
    return lines


# The card's work as the checks report it, with the times removed:
# "reading 0 ms in 79 reads of 316 KB, writing 1 ms in 94 writes of 292 KB,
# 2 ms in 30 syncs" becomes "79 reads of 316 KB, 94 writes of 292 KB, 30
# syncs".
CARD = re.compile(r"reading \d+ ms in (\d+ reads? of \d+ KB), writing \d+ ms in (\d+ writes? of \d+ KB), "
                  r"\d+ ms in (\d+ syncs?)")


def card(text: str) -> str:
    return CARD.sub(r"\1, \2, \3", text)


# The lines that the import check logs about a book, after "book N: ", and
# what the script keeps of each: the line as it is, a line built from it, or
# nothing.
IMPORT_LINES = [
    (re.compile(r"bundle: .*"), r"\g<0>"),
    (re.compile(r"opened in \d+ ms, reading \d+ ms in (\d+ reads? of \d+ KB); the package reader used \d+ bytes\."),
     r"opened: \1."),
    (re.compile(r"made in \d+ ms, (reading .*syncs?); (\d+ of its pictures in the book, found in \d+ pass(es)?\.)"),
     lambda match: f"made: {card(match.group(1))}; {match.group(2)}"),
    (re.compile(r"chapter (\d+): (.*); (\d+ dropped, \d+ steps?), \d+ ms, the card \d+ ms of it\."),
     r"chapter \1: \2; \3."),
    (re.compile(r"chapters: .*"), r"\g<0>"),
    (re.compile(r"\d+ blocks? begins? with a drop cap; .*"), r"\g<0>"),
    (re.compile(r"imported in \d+ ms, (reading .*syncs?)\."), lambda match: f"imported: {card(match.group(1))}."),
    (re.compile(r"the slowest chapter, \d+, took \d+ ms; the longest step of the importer \d+ us\."), None),
    (re.compile(r"memory: the parser \d+ bytes at the most, (the table of rules .*)"), r"memory: \1"),
    (re.compile(r"read back: \d+ bytes; .*"), r"\g<0>"),
    (re.compile(r"read back in \d+ ms, reading \d+ ms in (\d+ reads? of \d+ KB)\."), r"read back: \1."),
    (re.compile(r"characters: .*"), r"\g<0>"),
]

# The same for the lines that the pages check logs about a bundle, after
# "bundle N: ".
WAY = r"(down|up|entered)"
PAGES_LINES = [
    (re.compile(r"\d+ chapters? of \d+ documents?, .*"), r"\g<0>"),
    (re.compile(r"opened in \d+ us, (\d+ reads?); its chapters in \d+ us, (\d+ reads?), the slowest chapter \d+ us\."),
     r"opened: \1; its chapters: \2."),
    (re.compile(WAY + r": (\d+ pages?, \d+ lines?, \d+ cut short, .*)"), r"\1: \2"),
    (re.compile(WAY + r": \d+ ms, \d+ us a page; the card took \d+ ms of it, in (\d+ reads? of \d+ KB)\."), r"\1: \2."),
    (re.compile(WAY + r": (\d+ blocks? set, .*)"), r"\1: \2"),
    (re.compile(WAY + r": (\d+ characters? set for .*)"), r"\1: \2"),
    (re.compile(WAY + r": (\d+ steps?, .*)"), r"\1: \2"),
    (re.compile(WAY + r": the slowest page .*"), None),
    (re.compile(WAY + r": pages within .*"), None),
    (re.compile(r"down again, every step timed: .*"), None),
]


def kept(said: str, kinds: list) -> str | None:
    """What the script keeps of a line that a check logged about a book, or None to keep nothing.

    A line in a form that this script does not know fails the run.
    """
    for pattern, keep in kinds:
        match = pattern.fullmatch(said)
        if match:
            if keep is None:
                return None
            return keep(match) if callable(keep) else match.expand(keep)
    raise Failure(f"a line in a form that the script does not recognize: {said!r}")


def import_lines(lines: list[str]) -> tuple[list[str], dict[str, list[str]], dict[str, str]]:
    """The import check's lines: those about the run, each book's lines by the book's path under the books folder,
    and the path of each bundle's book."""
    run: list[str] = []
    books: dict[str, list[str]] = {}
    bundles: dict[str, str] = {}
    places: dict[str, str] = {}
    for line in lines:
        if line.startswith("import check: builds a bundle in "):
            match = re.fullmatch(r"import check: builds a bundle in /\.biblionaut/bundles of every EPUB under /books and imports "
                                 r"every chapter; (the parser has .*)", line)
            if not match:
                raise Failure(f"the import check's description of its run is not in the form that the script expects: "
                              f"{line!r}")
            run.append(f"import: {match.group(1)}")
            continue
        if "FAILED" in line:
            raise Failure(f"the import check: {line}")
        match = re.fullmatch(r"book (\d+): (.*)", line)
        if not match:
            continue  # A line about all the books together, which belongs to no single book.
        number, rest = match.groups()
        found = re.fullmatch(r"\d+ bytes, /books/(.+)", rest)
        if found:
            places[number] = found.group(1)
            books[found.group(1)] = []
            continue
        found = re.fullmatch(r"its bundle is /\.biblionaut/bundles/(.+)", rest)
        if found:
            bundles[found.group(1)] = places[number]
            continue
        line_kept = kept(rest, IMPORT_LINES)
        if line_kept is not None:
            books[places[number]].append(f"import: {line_kept}")
    return run, books, bundles


def pages_lines(lines: list[str], bundles: dict[str, str]) -> tuple[list[str], dict[str, list[str]]]:
    """The pages check's lines: those about the run, and each book's lines by the book's path under the books folder."""
    run: list[str] = []
    books: dict[str, list[str]] = {}
    names: dict[str, str] = {}
    for line in lines:
        if line.startswith("pages check: pages "):
            run.append("pages: " + line.removeprefix("pages check: pages "))
            continue
        if "FAILED" in line:
            raise Failure(f"the pages check: {line}")
        match = re.fullmatch(r"pages check: bundle (\d+) is /\.biblionaut/bundles/(.+)\.", line)
        if match:
            if match.group(2) not in bundles:
                raise Failure(f"the pages check read a bundle that the import check did not create: {line}")
            names[match.group(1)] = bundles[match.group(2)]
            books[names[match.group(1)]] = []
            continue
        match = re.fullmatch(r"pages check: bundle (\d+): (.*)", line)
        if not match:
            continue  # A line about all the bundles together.
        line_kept = kept(match.group(2), PAGES_LINES)
        if line_kept is not None:
            books[names[match.group(1)]].append(f"pages: {line_kept}")
    return run, books


def corpus_books() -> list[str]:
    return sorted(path.relative_to(CORPUS).as_posix() for path in CORPUS.rglob("*.epub"))


def baseline_lines(books: list[str] | None) -> list[str]:
    """The lines of the baseline: all of them, as they are in the file; or, given some books, the run's lines and
    then each of those books' lines, in the order that a run over those books alone would produce them."""
    lines = BASELINE.read_text(encoding="utf-8").splitlines() if BASELINE.is_file() else []
    if books is None:
        return lines
    run: list[str] = []
    by_book: dict[str, list[str]] = {}
    for line in lines:
        place = next((place for place in books if line.startswith(place + ": ")), None)
        if place is not None:
            by_book.setdefault(place, []).append(line)
        elif line.startswith(("import: ", "pages: ")):
            run.append(line)
    return laid_out(run, [(place, by_book.get(place, [])) for place in books])


def laid_out(run: list[str], books: list[tuple[str, list[str]]]) -> list[str]:
    """The run's lines, and then each book's lines after an empty line."""
    lines = list(run)
    for _, book in books:
        lines.append("")
        lines += book
    return lines


def costs(app: Path, trace: Path, work: Path, books: list[str]) -> list[str]:
    """The baseline's lines for these books, as the checks produce them now."""
    shutil.rmtree(work, ignore_errors=True)
    card_folder = work / "card"
    for place in books:
        (card_folder / "books" / place).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(CORPUS / place, card_folder / "books" / place)

    imported = run_check(app, trace, card_folder, work / "import.bin", "BN_IMPORT_CHECK",
                         "import check: the longest step: ", {"BN_IMPORT_CHECK_FOLDER": "/.biblionaut/bundles"})
    if "import check: passed." not in imported:
        raise Failure("the import check did not pass:\n" + "\n".join(imported[-20:]))
    run, by_book, bundles = import_lines(imported)
    set_in_pages = run_check(app, trace, card_folder, work / "pages.bin", "BN_PAGES_CHECK",
                             "pages check: the longest step: ", {})
    if "pages check: passed." not in set_in_pages:
        raise Failure("the pages check did not pass:\n" + "\n".join(set_in_pages[-20:]))
    pages_run, pages_by_book = pages_lines(set_in_pages, bundles)

    if sorted(by_book) != books:
        raise Failure(f"the import check read {sorted(by_book)}, and the card holds {books}")
    return laid_out(run + pages_run, [(place, [f"{place}: {line}" for line in by_book[place] +
                                               pages_by_book.get(place, [])]) for place in books])


def main() -> int:
    parser = argparse.ArgumentParser(usage=__doc__, add_help=False)
    parser.add_argument("--rewrite", action="store_true")
    parser.add_argument("--few", action="store_true")
    parser.add_argument("--tools")
    parser.add_argument("--app")
    parser.add_argument("--trace")
    parser.add_argument("--work")
    options = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    sys.stderr.reconfigure(encoding="utf-8", newline="\n")
    app = tool(options.app, options.tools, "app/desktop", "biblionaut-desktop")
    trace = tool(options.trace, options.tools, "tools/trace", "bn-trace")
    if options.rewrite and options.few:
        print("check-costs: --rewrite rewrites the baseline from every book, so it cannot be combined with --few",
              file=sys.stderr)
        return 2
    if app is None or trace is None:
        print("check-costs: the desktop application or bn-trace is not built; build them with cmake --build "
              "--preset host-release", file=sys.stderr)
        return 2

    books = sorted(FEW) if options.few else corpus_books()
    try:
        if options.work:
            got = costs(app, trace, Path(options.work).resolve(), books)
        else:
            with tempfile.TemporaryDirectory(prefix="bn-check-costs-") as work:
                got = costs(app, trace, Path(work), books)
    except Failure as failure:
        print(f"FAILED: {failure}")
        return 1
    text = "\n".join(got) + "\n"
    if options.rewrite:
        BASELINE.write_text(text, encoding="utf-8", newline="\n")
        print(f"{BASELINE.relative_to(REPOSITORY).as_posix()}: {len(got)} lines written")
        return 0

    expected = baseline_lines(books if options.few else None)
    if expected == got:
        print(f"{len(books)} books{' (--few)' if options.few else ''}, {sum(1 for line in got if line)} lines, every "
              "line matches the baseline")
        return 0
    # Each line names its book, so the script shows the differing lines
    # without their positions in the file.
    differences = [line for line in difflib.unified_diff(expected, got, n=0, lineterm="")
                   if not line.startswith(("---", "+++", "@@"))]
    print(f"The costs differ from the baseline ({BASELINE.relative_to(REPOSITORY).as_posix()}): - marks a line of "
          "the baseline, + a line that the checks report now.")
    for line in differences[:MOST_SHOWN]:
        print(line)
    if len(differences) > MOST_SHOWN:
        print(f"... and {len(differences) - MOST_SHOWN} more lines")
    print(f"If the change is meant to move them, rewrite the baseline in the same change: {REWRITE}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
