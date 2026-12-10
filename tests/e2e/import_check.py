#!/usr/bin/env python3
"""End-to-end check of the import check, run by CTest.

A device runs the import check (reader/import_check.h) to measure what
importing its books costs, and whether it produces the same result as a
computer: it makes a bundle of every EPUB under the card's books folder,
imports every chapter, and reads the bundle back. This test runs it in
the desktop application, over a folder that stands in for the card, on
books that the test generates: one whose documents end in each way that a
document can (and one of them is empty), one with a style sheet, drop
caps and languages, one with a table of contents, and one whose table of
contents becomes invalid partway through, with two of them in a subfolder
of the books folder.

The test compares what the check reports for each book with `bn-bundle`:
the bundle that `bn-bundle make` and `bn-bundle import` make of the same
book must be the check's, byte for byte after its first page; `bn-bundle
figures` must report for it, line for line, what the check reported (the
bundle, each chapter, the chapters together, and the two checksums); and
the drop caps, the importer's steps and the memory used must be those
that `bn-bundle import` printed.

Then it tests the book viewer's folder of bundles, which the check is
told to make its bundles in and makes with the folder above it; a
file that is not a book, which fails the run while the check still
imports the others, and which leaves no bundle; and a card with no book
at all.

usage: import_check.py APP BN_TRACE BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
import import_tool  # noqa: E402
from book_chapters import BROKEN, NOTHING, WHOLE  # noqa: E402
from document_count import write_book, xhtml  # noqa: E402
from epub_tool import Failure, expect  # noqa: E402

PAGE_BYTES = 4096  # A bundle's first page, which records when the EPUB was written and what made the bundle.
LAST_LINE = "import check: the longest step: "


def run(command: list, **more) -> subprocess.CompletedProcess:
    return subprocess.run([str(part) for part in command], capture_output=True, check=False, **more)


def said(command: list) -> list[str]:
    """What a tool printed; the tool must have exited successfully."""
    result = run(command)
    expect(result.returncode == 0,
           f"{' '.join(str(part) for part in command)} exited with {result.returncode} and printed "
           f"{result.stderr!r}")
    return result.stdout.decode("utf-8", "replace").splitlines()


def log_lines(trace_tool: Path, capture: Path) -> list[str]:
    lines = []
    for line in said([trace_tool, capture]):
        match = re.match(r"\[\s*[\d.]+\] log  (.*)$", line)
        if match:
            lines.append(match.group(1))
    return lines


def run_check(app: Path, trace_tool: Path, card: Path, capture: Path, folder: str | None = None) -> list[str]:
    """Runs the check until it has logged its last line, which this function looks for in what the application has
    sent so far, and for no longer than ten minutes."""
    capture.unlink(missing_ok=True)
    environment = dict(os.environ, BN_SERIAL_OUT=str(capture), BN_STORAGE=str(card), BN_IMPORT_CHECK="1",
                       BN_DISPLAY_SPEED="20")
    for other in ("BN_STORAGE_CHECK", "BN_BOOK_CHECK", "BN_BOOK_CHECK_BRIEF", "BN_LAYOUT_CHECK", "BN_PAGES_CHECK",
                  "BN_IMPORT_CHECK_FOLDER"):
        environment.pop(other, None)
    if folder is not None:
        environment["BN_IMPORT_CHECK_FOLDER"] = folder
    limit = 600
    application = subprocess.Popen([str(app), "--run-ms", str(limit * 1000)], env=environment,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    began = time.monotonic()
    said_its_last = False
    try:
        while application.poll() is None and time.monotonic() - began < limit + 30:
            if capture.exists() and LAST_LINE.encode() in capture.read_bytes():
                said_its_last = True
                break
            time.sleep(0.1)
    finally:
        if application.poll() is None:
            application.terminate()
        errors = application.communicate()[1]
    expect(said_its_last, f"the import check had not logged its last line after {time.monotonic() - began:.0f} s; the "
           f"application exited with {application.returncode} and printed {errors!r}")
    return log_lines(trace_tool, capture)


def said_of_books(lines: list[str]) -> dict[str, list[str]]:
    """What the check reported for each book, by the book's path on the card, without the "book N: " of each line."""
    paths: dict[str, str] = {}
    found: dict[str, list[str]] = {}
    for line in lines:
        match = re.fullmatch(r"book (\d+): (\d+) bytes, (/.+)", line)
        if match:
            paths[match.group(1)] = match.group(3)
            found[match.group(3)] = []
            continue
        match = re.fullmatch(r"book (\d+): (.*)", line)
        if match and match.group(1) in paths:
            found[paths[match.group(1)]].append(match.group(2))
    return found


def bundle_name(book: str) -> str:
    """The name of the bundle of the book at `book`, a path under the books folder, as the book viewer names it: the
    EPUB's name without .epub, cut to 64 bytes between two characters, a tilde, the CRC-32 of the EPUB's path on the
    card with A to Z in lower case, and .bundle."""
    path = ("/books/" + book).encode()
    name = path.rsplit(b"/", 1)[-1]
    if name.lower().endswith(b".epub"):
        name = name[:-len(b".epub")]
    if len(name) > 64:
        cut = 64
        while cut > 0 and name[cut] & 0xC0 == 0x80:
            cut -= 1
        name = name[:cut]
    folded = path.translate(bytes.maketrans(b"ABCDEFGHIJKLMNOPQRSTUVWXYZ", b"abcdefghijklmnopqrstuvwxyz"))
    return name.decode() + f"~{zlib.crc32(folded):08x}.bundle"


def check_book(bundle_tool: Path, card: Path, folder: str, book: str, of_book: list[str], work: Path) -> None:
    """Compares what the import check reported for the book at `book` under the books folder, and the bundle that it
    made of the book, with what `bn-bundle` makes of the same book and reports about it."""
    epub = card / "books" / book
    made = card / folder.strip("/") / bundle_name(book)
    expect(made.is_file(), f"{book}: the import check did not write {made}")
    expect("its bundle is /" + folder.strip("/") + "/" + bundle_name(book) in of_book,
           f"{book}: the import check did not log where its bundle is:\n" + "\n".join(of_book))
    tool_made = work / "tool" / bundle_name(book)
    tool_made.parent.mkdir(parents=True, exist_ok=True)
    tool_made.unlink(missing_ok=True)
    said([bundle_tool, "make", epub, tool_made])
    imported = said([bundle_tool, "import", epub, tool_made, "all"])
    figures = said([bundle_tool, "figures", tool_made])
    characters = [line for line in figures if line.startswith("characters: ")]
    expect(len(characters) == 1, f"{book}: bn-bundle figures does not print exactly one characters line: {characters}")

    # The bundle itself: the tool's, after the page that records what made it; and that first page records that the
    # check made it.
    expect(made.read_bytes()[PAGE_BYTES:] == tool_made.read_bytes()[PAGE_BYTES:],
           f"{book}: the import check's bundle differs from bn-bundle's after its first page")
    expect(said([bundle_tool, "figures", made]) == figures,
           f"{book}: bn-bundle figures reports differently for the import check's bundle and for its own")
    info = said([bundle_tool, "info", made])
    expect("made by: import check" in info,
           f"{book}: the import check's bundle does not record that the import check made it")
    expect(info[-1] == "tables: ok ok ok ok",
           f"{book}: bn-bundle info reports the tables of the import check's bundle as "
           f"{info[-1]!r}")

    # What the check reported that the tool also reports about a bundle, in the tool's words.
    facts = []
    costs = {}
    for line in of_book:
        match = re.fullmatch(r"(chapter (\d+): .*?); (\d+) dropped, (\d+) steps?, \d+ ms, the card \d+ ms of it\.", line)
        if match:
            facts.append(match.group(1))
            costs[int(match.group(2))] = (int(match.group(3)), int(match.group(4)))
        elif line.startswith(("bundle: ", "chapters: ", "read back: ", "characters: ")):
            facts.append(line)
    expect(facts == figures,
           f"{book}: the import check logged\n  " + "\n  ".join(facts) + "\nand bn-bundle figures prints\n  " +
           "\n  ".join(figures))

    # What only importing knows: each chapter's drop caps and steps, its pictures, and the memory used.
    tool_costs = {}
    pictures = [0, 0, 0, 0]
    for line in imported:
        match = re.match(r"chapter (\d+) \S+ .* dropped=(\d+) .* pictures=(\d+) pictures_unknown=(\d+) "
                         r"pictures_alone=(\d+) pictures_sized=(\d+) .*steps=(\d+) ", line)
        if match:
            tool_costs[int(match.group(1))] = (int(match.group(2)), int(match.group(7)))
            pictures = [had + int(match.group(at)) for at, had in zip((3, 4, 5, 6), pictures)]
    expect(costs == tool_costs, f"{book}: the import check's drop caps and steps by chapter are {costs}, and "
           f"bn-bundle import's are {tool_costs}")
    memory = re.fullmatch(r"memory .* parser_used=(\d+) .* rules_used=(\d+) .*", imported[-1])
    expect(memory is not None, f"{book}: bn-bundle import printed an unexpected last line: {imported[-1]!r}")
    wanted = f"memory: the parser {memory.group(1)} bytes at the most, the table of rules {memory.group(2)} ("
    expect(any(line.startswith(wanted) for line in of_book), f"{book}: the import check did not log {wanted!r}:\n" +
           "\n".join(of_book))
    dropped = sum(cost[0] for cost in tool_costs.values())
    steps = sum(cost[1] for cost in tool_costs.values())
    wanted = (f"{dropped} block{' begins' if dropped == 1 else 's begin'} with a drop cap; the importer took "
              f"{steps} step{'' if steps == 1 else 's'}; {pictures[0]} picture{'' if pictures[0] == 1 else 's'}, "
              f"{pictures[1]} of them none of the book's, {pictures[2]} standing by themselves; {pictures[3]} "
              f"size{'' if pictures[3] == 1 else 's'} read.")
    expect(wanted in of_book, f"{book}: the import check did not log {wanted!r}:\n" + "\n".join(of_book))
    for begun in ("opened in ", "made in ", "imported in ", "the slowest chapter, ", "read back in "):
        expect(any(line.startswith(begun) for line in of_book), f"{book}: the import check logged no line that begins "
               f"{begun!r}:\n" + "\n".join(of_book))


def main() -> int:
    if len(sys.argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    app, trace_tool, bundle_tool = (Path(arg) for arg in sys.argv[1:4])
    work = Path(sys.argv[4])
    shutil.rmtree(work, ignore_errors=True)
    card = work / "card"
    books = card / "books"
    (books / "shelf").mkdir(parents=True)
    try:
        # A book whose documents end in each way one can.
        page = "application/xhtml+xml"
        write_book(books / "five-ways.epub", "Five Ways",
                   [("whole", "whole.xhtml", page), ("broken", "broken.xhtml", page), ("nothing", "nothing.xhtml", page),
                    ("plate", "plate.bin", "image/jpeg"), ("gone", "gone.xhtml", page), ("empty", "empty.xhtml", page)],
                   ["whole", "broken", "nothing", "plate", "gone", "empty"],
                   {"whole.xhtml": WHOLE, "broken.xhtml": BROKEN, "nothing.xhtml": NOTHING, "plate.bin": b"not read",
                    "empty.xhtml": xhtml("")})
        # One with a style sheet, drop caps, languages and everything in the importer's own test document; and a
        # long chapter after it.
        document = import_tool.DOCUMENT
        long_one = xhtml("".join(f"<p>Paragraph {number} of a long chapter, which goes on for a while about the "
                                 f"harbour and its lamp.</p>\n" for number in range(700)))
        write_book(books / "shelf" / "styled.epub", "Styled",
                   [("one", "one.xhtml", page), ("css", "import.css", "text/css"), ("long", "long.xhtml", page)],
                   ["one", "long"],
                   {"one.xhtml": document if isinstance(document, bytes) else document.encode(),
                    "import.css": import_tool.SHEET, "long.xhtml": long_one})
        # One with a table of contents.
        package, files = epub_tool.novel(12, "3.0")
        epub_tool.write_book(books / "shelf" / "novel.epub", "OEBPS/content.opf", package, files, None)
        # And one whose table of contents becomes invalid partway through: the check still makes its bundle, which
        # records that something is amiss with the book.
        package, files = epub_tool.novel(12, "2.0")
        files["OEBPS/toc.ncx"] = files["OEBPS/toc.ncx"][:len(files["OEBPS/toc.ncx"]) // 2] + b"</wrong>"
        epub_tool.write_book(books / "torn.epub", "OEBPS/content.opf", package, files, None)
        # And files that are not books, which the check skips.
        (books / "notes.txt").write_text("not a book\n")
        (books / "._five-ways.epub").write_bytes(b"what a Mac leaves beside a file")
        made = ["five-ways.epub", "shelf/styled.epub", "shelf/novel.epub", "torn.epub"]

        lines = run_check(app, trace_tool, card, work / "capture.bin")
        expect("import check: passed." in lines, "the import check did not pass:\n" + "\n".join(lines))
        expect(lines[0].startswith("import check: builds a bundle in /imported of every EPUB under /books and imports "
                                   "every chapter; "),
               f"the import check's first line is {lines[0]!r}")
        of_books = said_of_books(lines)
        expect(sorted(of_books) == sorted("/books/" + book for book in made),
               f"the import check imported {sorted(of_books)}")
        for book in made:
            check_book(bundle_tool, card, "/imported", book, of_books["/books/" + book], work)
        expect(sorted(path.name for path in (card / "imported").iterdir()) == sorted(bundle_name(book) for book in made),
               f"the import check's folder contains {sorted(path.name for path in (card / 'imported').iterdir())}")
        expect(any(re.fullmatch(r"import check: 4 books, \d+ documents: .*", line) for line in lines),
               "the import check did not log the totals for four books:\n" + "\n".join(lines))
        torn = [line for line in of_books["/books/torn.epub"] if line.startswith("bundle: ")]
        expect(len(torn) == 1 and torn[0].endswith(" Amiss: 1."),
               f"for the book whose table of contents is invalid, the import check logged {torn}")
        expect(not any(" Amiss: " in line for line in of_books["/books/shelf/novel.epub"]),
               "the import check reports something amiss with a book that has nothing amiss")
        # Every way a document ends is in the first book.
        five = "\n".join(of_books["/books/five-ways.epub"])
        for wanted in ("chapter 0: whole, 3 blocks, 39 characters, ", "chapter 1: cut short (not XML), 1 block, 5 "
                       "characters, ", "chapter 2: refused (not XML);", "chapter 3: no document;", "chapter 4: refused "
                       "(no file);", "chapter 5: whole, 0 blocks, 0 characters, ", "chapters: 2 whole, 1 cut short, 2 "
                       "refused, 1 no document; 4 blocks, 44 characters, 0 left out; "):
            expect(wanted in five, f"for the book of five ways, the import check did not log {wanted!r}:\n{five}")
        expect(re.search(r"\n[1-9]\d* blocks? begins? with a drop cap; ",
                         "\n" + "\n".join(of_books["/books/shelf/styled.epub"])) is not None,
               "the import check reports no drop cap in the styled book:\n" +
               "\n".join(of_books["/books/shelf/styled.epub"]))

        # In the folder that the test names to the check: the same bundles there, and the other folder unchanged.
        before = {path.name: path.read_bytes() for path in (card / "imported").iterdir()}
        # The book viewer's folder, which the check makes, and the folder above it.
        bundles = card / ".biblionaut" / "bundles"
        lines = run_check(app, trace_tool, card, work / "capture.bin", "/.biblionaut/bundles")
        expect("import check: passed." in lines,
               "the import check did not pass when given a folder:\n" + "\n".join(lines))
        of_books = said_of_books(lines)
        for book in made:
            check_book(bundle_tool, card, "/.biblionaut/bundles", book, of_books["/books/" + book], work)
        # Run again, with another file in the folder.
        (bundles / "other.bundle").write_bytes(b"another's")
        lines = run_check(app, trace_tool, card, work / "capture.bin", "/.biblionaut/bundles")
        expect("import check: passed." in lines,
               "the import check did not pass when given a folder that it made:\n" + "\n".join(lines))
        expect((bundles / "other.bundle").read_bytes() == b"another's",
               "the import check changed a file that it did not write")
        expect({path.name: path.read_bytes() for path in (card / "imported").iterdir()} == before,
               "the import check changed a folder that it was not given")

        # A file that is not a book fails the run; the check still imports the others, and makes no bundle of it.
        shutil.rmtree(card / "imported")
        (books / "none.epub").write_bytes(b"not a ZIP file at all " * 100)
        lines = run_check(app, trace_tool, card, work / "capture.bin")
        expect("import check: passed." not in lines, "the import check passed with a file that is not a book")
        expect("import check: FAILED: 1 of 5 books failed: the check could not import it, or could not read its "
               "bundle back as written." in lines,
               "the import check did not log that one book of five failed:\n" + "\n".join(lines))
        expect(any(re.fullmatch(r"book \d+: FAILED\. the importer cannot read the EPUB as a ZIP file: .*\.", line)
                   for line in lines), "the import check did not log which book failed, or how:\n" + "\n".join(lines))
        of_books = said_of_books(lines)
        for book in made:
            check_book(bundle_tool, card, "/imported", book, of_books["/books/" + book], work)
        expect(not (card / "imported" / "none.bundle").exists(),
               "the import check left a bundle of the file that is not a book")

        # No book anywhere.
        empty = work / "empty"
        (empty / "books").mkdir(parents=True)
        lines = run_check(app, trace_tool, empty, work / "capture.bin")
        expect("import check: FAILED. No book found: put a file ending in .epub in /books." in lines,
               "with no book, the import check logged:\n" + "\n".join(lines))
        expect("import check: passed." not in lines, "the import check passed with no book")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print("the import check, in the desktop application: 4 books imported three times, each compared with "
          "bn-bundle; a folder given to it; a file that is not a book; no book")
    return 0


if __name__ == "__main__":
    sys.exit(main())
