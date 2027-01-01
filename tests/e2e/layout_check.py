#!/usr/bin/env python3
"""End-to-end check of the layout check, run by CTest.

A device runs the layout check (checks/layout_check.h) to measure how long
the layout code takes there, and whether it lays out the text on its card
in the same lines as the desktop does. Here the desktop application runs it
over a folder that stands in for the card, and the test compares the
figures that the check reports for each way it lays out the text with what
`bn-lines --figures` prints for the same file and table: the same
paragraphs, bytes and lines, the same hyphens, the same words asked about
and bytes measured, the same calls of the setter and the most work in one
of them, and the same checksum of the lines. A run on a device is compared
with the desktop in the same way.

tools/layout-text.py makes the text on the card from books that the test
generates, and the test checks what the script makes of one of them against
a reading of that book written out by hand. With no table on the card, the
application gives the check the table for American English that the build
made, and the test passes bn-lines the same table from the file that the
build wrote it to (BUILT_IN_TABLE).

usage: layout_check.py APP BN_TRACE BN_LINES BN_HYPHEN LAYOUT_TEXT BUILT_IN_TABLE WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from support import Failure, expect, log_lines, run, run_application  # noqa: E402


# ---- Books ----

def write_book(path: Path, documents: list[tuple[str, str]], spine: list[str], package: bool = True) -> None:
    """An EPUB of `documents` (name, XHTML), read in the order of `spine`."""
    manifest = "".join(f'<item id="d{number}" href="{name}" media-type="application/xhtml+xml"/>'
                       for number, (name, _) in enumerate(documents))
    ids = {name: f"d{number}" for number, (name, _) in enumerate(documents)}
    itemrefs = "".join(f'<itemref idref="{ids[name]}"/>' for name in spine)
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
        if package:
            archive.writestr("META-INF/container.xml",
                             '<container><rootfiles><rootfile full-path="OEBPS/content.opf"/></rootfiles></container>')
            archive.writestr("OEBPS/content.opf",
                             '<package xmlns="http://www.idpf.org/2007/opf" version="3.0">'
                             f"<manifest>{manifest}</manifest><spine>{itemrefs}</spine></package>",
                             zipfile.ZIP_DEFLATED)
        for name, text in documents:
            archive.writestr(f"OEBPS/{name}", text, zipfile.ZIP_DEFLATED)


def xhtml(body: str, head: str = "") -> str:
    return ('<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml">'
            f"<head>{head}</head>\n<body>\n{body}\n</body></html>\n")


# A book whose paragraphs are known: its documents are in the ZIP file in a
# different order from its spine's, and one is not in the spine at all.
KNOWN_FIRST = xhtml(
    "<h1>Chapter   One</h1>\n"
    "<p>The lamp was <i>lit</i> before\n  anyone had asked for it.</p>\n"
    "<p>A line<br/>ended, and <em>a word in <b>two</b> styles</em> &amp; an asterisk * too.</p>\n"
    "<div><p>Inside a div.</p>Then text after it.</div>\n"
    '<script>var left = "out";</script>\n'
    "<p>   </p>\n"
    "<p><br/><br/>Two<br/><br/>breaks<br/></p>",
    head="<title>Left out</title><style>p { margin: 0 }</style>")
KNOWN_SECOND = xhtml(
    "<section><h2>Two</h2><ul><li>first</li><li>second <strong>strong</strong></li></ul>"
    "<table><tr><td>cell</td><td>other</td></tr></table><p>Last&#160;one.</p></section>")
KNOWN_NOTES = xhtml("<p>Not in the spine.</p>")
KNOWN_TEXT = "\n\n".join([
    "Chapter One",
    "The lamp was *lit* before anyone had asked for it.",
    "A line\nended, and *a word in two styles* & an asterisk ∗ too.",
    "Inside a div.",
    "Then text after it.",
    "Two\n \nbreaks",
    "Two",
    "first",
    "second *strong",
    "cell",
    "other",
    "Last one.",
]) + "\n"

LETTERS = "abcdeilmnorstu"
PATTERNS = "a1b e1l 1ti n1n o1r 2st s1t 1mu r1d 1ce i1o"


def made_up_book(path: Path, seed: int) -> None:
    """A long book of made-up words, some long enough to need breaking."""
    rng = random.Random(seed)
    documents = []
    for chapter in range(4):
        paragraphs = []
        for _ in range(rng.randint(30, 60)):
            words = []
            for _ in range(rng.randint(3, 160)):
                word = "".join(rng.choice(LETTERS) for _ in range(rng.choice([2, 3, 4, 5, 7, 9, 12, 15])))
                if rng.randrange(12) == 0:
                    word = f"<i>{word}</i>"
                elif rng.randrange(25) == 0:
                    word += "<br/>"
                words.append(word)
            paragraphs.append("<p>" + " ".join(words) + "</p>")
        documents.append((f"chapter{chapter}.xhtml", xhtml("\n".join(paragraphs))))
    write_book(path, documents, [name for name, _ in documents])


# ---- What the check and bn-lines report ----

def run_layout_check(app: Path, trace_tool: Path, card: Path, capture: Path) -> list[str]:
    """Runs the check until it has logged its last line, giving it more time after each run in which it has not."""
    lines: list[str] = []
    for milliseconds in (3_000, 12_000, 60_000):
        result = run_application(app, milliseconds, BN_SERIAL_OUT=capture, BN_STORAGE=card, BN_LAYOUT_CHECK=1,
                                 BN_DISPLAY_SPEED=20)
        expect(result.returncode == 0, f"the desktop application exited with {result.returncode}: {result.stderr!r}")
        lines = log_lines(trace_tool, capture)
        if any(line.startswith("layout check: the longest step: ") for line in lines):
            break
    return lines


def settings_in(lines: list[str]) -> dict[str, dict[str, int]]:
    """What the check reported for each way of laying out the text, by its name."""
    found: dict[str, dict[str, int]] = {}
    for line in lines:
        match = re.match(r"layout check: ((?:not )?hyphenated(?:, every call timed)?): (\d+) paragraphs?, (\d+) bytes, "
                         r"(\d+) lines? \((\d+) with a hyphen, (\d+) too wide\); checksum ([0-9a-f]{8})\.$", line)
        if match:
            found.setdefault(match.group(1), {}).update(
                paragraphs=int(match.group(2)), bytes=int(match.group(3)), lines=int(match.group(4)),
                hyphens=int(match.group(5)), too_wide=int(match.group(6)), checksum=int(match.group(7), 16))
        match = re.match(r"layout check: ((?:not )?hyphenated(?:, every call timed)?): (\d+) words? asked about, "
                         r"(\d+) last-resort breaks?, (\d+) lines? settled early in (\d+), (\d+) cut short; "
                         r"(\d+) nodes; (\d+) bytes measured\.$", line)
        if match:
            found.setdefault(match.group(1), {}).update(
                words_asked=int(match.group(2)), last_resort=int(match.group(3)), early=int(match.group(4)),
                early_paragraphs=int(match.group(5)), cut_short=int(match.group(6)), nodes=int(match.group(7)),
                measured=int(match.group(8)))
        match = re.match(r"layout check: ((?:not )?hyphenated(?:, every call timed)?): the longest paragraph .*; the most "
                         r"work in a call: setter (\d+), breaker (\d+), hyphenator \d+\.$", line)
        if match:
            found.setdefault(match.group(1), {}).update(setter_work=int(match.group(2)), breaker_work=int(match.group(3)))
        match = re.match(r"layout check: ((?:not )?hyphenated(?:, every call timed)?): (\d+) calls?"
                         r"(?:, the longest \d+ us)?\.$", line)
        if match:
            found.setdefault(match.group(1), {}).update(calls=int(match.group(2)))
    return found


def figures_of(lines_tool: Path, text: Path, table: Path | None) -> dict[str, int]:
    """What bn-lines --figures prints for the file, in the check's terms."""
    result = run(lines_tool, text, "--figures", *(["--table", table] if table else []))
    expect(result.returncode == 0, f"bn-lines exited with {result.returncode}: {result.stderr!r}")
    printed = result.stdout.decode()
    pattern = (r"paragraphs (\d+), bytes of text (\d+), lines (\d+), the most in one paragraph \d+\n"
               r"lines with a hyphen shown (\d+), too wide (\d+)\n"
               r"words the hyphenator was asked about (\d+), last-resort breaks (\d+)\n"
               r"lines settled early (\d+), in (\d+) paragraphs; lines cut short when the records ran out (\d+)\n"
               r"most nodes in use at once (\d+) of \d+\n"
               r"calls (\d+); the most work in a call: setter (\d+) of \d+, breaker (\d+) of \d+\n"
               r"bytes measured (\d+); checksum of the lines ([0-9a-f]{8})\n$")
    match = re.match(pattern, printed)
    expect(match is not None, f"bn-lines printed figures that the test cannot parse:\n{printed}")
    names = ["paragraphs", "bytes", "lines", "hyphens", "too_wide", "words_asked", "last_resort", "early",
             "early_paragraphs", "cut_short", "nodes", "calls", "setter_work", "breaker_work", "measured"]
    figures = {name: int(match.group(number + 1)) for number, name in enumerate(names)}
    figures["checksum"] = int(match.group(len(names) + 1), 16)
    return figures


def compare(said: dict[str, dict[str, int]], name: str, expected: dict[str, int], everything: str) -> None:
    expect(name in said, f"the layout check logged nothing about the setting {name!r}:\n{everything}")
    for figure, value in expected.items():
        expect(said[name].get(figure) == value,
               f"{name}: {figure} is {said[name].get(figure)} in the check and {value} in bn-lines:\n{everything}")


# ---- The test ----

def main() -> int:
    if len(sys.argv) != 8:
        print(__doc__, file=sys.stderr)
        return 2
    app, trace_tool, lines_tool, hyphen_tool, layout_text, built_in, work = (Path(argument)
                                                                             for argument in sys.argv[1:])
    shutil.rmtree(work, ignore_errors=True)
    books = work / "books"
    card = work / "card"
    layout = card / "layout"
    books.mkdir(parents=True)
    layout.mkdir(parents=True)
    capture = work / "capture.bin"
    try:
        # What the script makes of a book whose paragraphs are known.
        known = books / "a-known.epub"
        write_book(known, [("notes.xhtml", KNOWN_NOTES), ("second.xhtml", KNOWN_SECOND), ("first.xhtml", KNOWN_FIRST)],
                   ["first.xhtml", "second.xhtml"])
        made = run(sys.executable, "-I", layout_text, known)
        expect(made.returncode == 0, f"layout-text.py exited with {made.returncode}: {made.stderr.decode()}")
        expect(made.stdout.decode("utf-8") == KNOWN_TEXT,
               f"layout-text.py wrote the known book as:\n{made.stdout.decode('utf-8')!r}\ninstead of:\n"
               f"{KNOWN_TEXT!r}")
        # A book with no package is read in the order of its ZIP file.
        unpackaged = work / "unpackaged.epub"
        write_book(unpackaged, [("b.xhtml", xhtml("<p>Bee.</p>")), ("a.xhtml", xhtml("<p>Ay.</p>"))], [],
                   package=False)
        made = run(sys.executable, "-I", layout_text, unpackaged)
        expect(made.stdout.decode() == "Bee.\n\nAy.\n",
               f"layout-text.py wrote a book with no package as {made.stdout.decode()!r}")

        # The card: the text of some books, and a table for their words.
        for seed in range(1, 4):
            made_up_book(books / f"made-up-{seed}.epub", seed)
        text = layout / "paragraphs.txt"
        made = run(sys.executable, "-I", layout_text, books, "--out", text)
        expect(made.returncode == 0, f"layout-text.py exited with {made.returncode}: {made.stderr.decode()}")
        expect(re.match(r"layout-text: 4 books, 14 documents, \d+ paragraphs, \d+ bytes\n$", made.stderr.decode())
               is not None, f"layout-text.py printed an unexpected summary: {made.stderr.decode()!r}")
        patterns = work / "patterns.txt"
        patterns.write_text(PATTERNS)
        table = layout / "hyphenation.bnhy"
        packed = run(hyphen_tool, "pack", patterns, "--out", table, "--language", "x-made-up", "--left", 2,
                     "--right", 2)
        expect(packed.returncode == 0, f"bn-hyphen failed to pack the patterns: {packed.stderr.decode()}")

        lines = run_layout_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("layout check: passed." in lines, f"the layout check should pass:\n{everything}")
        said = settings_in(lines)
        expect(list(said) == ["hyphenated", "not hyphenated", "hyphenated, every call timed"],
               f"the layout check should report the three settings, in order:\n{everything}")
        hyphenated = figures_of(lines_tool, text, table)
        plain = figures_of(lines_tool, text, None)
        expect(hyphenated["hyphens"] > 50, f"bn-lines should hyphenate more than 50 lines of the text: {hyphenated}")
        expect(hyphenated["checksum"] != plain["checksum"], "hyphenating should change the lines")
        compare(said, "hyphenated", hyphenated, everything)
        compare(said, "not hyphenated", plain, everything)
        compare(said, "hyphenated, every call timed", hyphenated, everything)
        for expected_line in (r"layout check: the made-up face alone measured 65536 bytes in \d+ us "
                              r"\(\d+ KB/s\)\.",
                              r"layout check: breaker, 1024 nodes: the longest call \d+ us, the most work \d+ of "
                              r"544768; 6148 calls in \d+ us\.",
                              r"layout check: table: \d+ bytes, read in \d+ ms; at least 2 letters before a break "
                              r"and 2 after\.",
                              r"layout check: hyphenated, every call timed: \d+ calls, the longest \d+ us\.",
                              rf"layout check: text: {text.stat().st_size} bytes in /layout/paragraphs\.txt\."):
            expect(any(re.fullmatch(expected_line, line) for line in lines),
                   f"the layout check logged no line like {expected_line!r}:\n{everything}")

        # Without a table on the card, the check uses the built-in one.
        table.unlink()
        lines = run_layout_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("layout check: passed." in lines, f"without a table, the layout check should pass:\n{everything}")
        expect(f"layout check: no table at /layout/hyphenation.bnhy (not found): using the built-in table, "
               f"{built_in.stat().st_size} bytes; at least 2 letters before a break and 3 after." in lines,
               f"without a table on the card, the layout check should log that it uses the built-in one:\n{everything}")
        said = settings_in(lines)
        expect(list(said) == ["hyphenated", "not hyphenated", "hyphenated, every call timed"],
               f"with the built-in table, the layout check should report the three settings:\n{everything}")
        english = figures_of(lines_tool, text, built_in)
        expect(english["hyphens"] > 0, f"the English table should break some of the made-up words: {english}")
        expect(english["checksum"] != hyphenated["checksum"], "the built-in table should set other lines")
        compare(said, "hyphenated", english, everything)
        compare(said, "not hyphenated", plain, everything)
        compare(said, "hyphenated, every call timed", english, everything)

        # Text whose ends of lines, paragraphs and runs fall in other places of the pieces that the check lays out in a
        # step: line ends of two bytes or one, carriage returns inside a line, empty lines in a row, an asterisk every
        # few words, and a paragraph longer than the check reads at once.
        # It begins with empty lines in a row, and an asterisk 1,024 bytes after the first of them: the check begins its
        # next step after the empty line that ends a paragraph, so this step ends at that asterisk.
        rng = random.Random(9)
        first = "one paragraph\n\n"
        pieces = [first, "\n\n", ("a word " * 150)[:1_022], "*styled* words\n\n"]
        for _ in range(4_000):
            pieces.append(rng.choice(["harbour ", "lamp ", "a ", "*", "evening\r", "abab ", "\n", "\r\n"]))
            if rng.randrange(60) == 0:
                pieces.append(rng.choice(["\n\n", "\r\n\r\n", "\n\n\n\r\n"]))
        text.write_bytes(("".join(pieces) + "\n\n" + "one long paragraph " * 700 + "\r\n\r\nand its end\r").encode())
        lines = run_layout_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("layout check: passed." in lines, f"the layout check should pass:\n{everything}")
        said = settings_in(lines)
        compare(said, "hyphenated", figures_of(lines_tool, text, built_in), everything)
        compare(said, "not hyphenated", figures_of(lines_tool, text, None), everything)

        # With a file that holds no text, or without the file, the check fails, and reports how to make it.
        text.write_bytes(b"")
        lines = run_layout_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("layout check: FAILED. The file /layout/paragraphs.txt holds no text: make it again with "
               "tools/layout-text.py." in lines and "layout check: passed." not in lines,
               f"with an empty file, the layout check should fail:\n{everything}")
        text.unlink()
        lines = run_layout_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("layout check: FAILED. No text at /layout/paragraphs.txt (not found): make it with "
               "tools/layout-text.py." in lines, f"without the text, the layout check should fail:\n{everything}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"the layout check agrees with bn-lines about {hyphenated['paragraphs']} paragraphs, set three ways: "
          f"{hyphenated['lines']} lines hyphenated ({hyphenated['hyphens']} with a hyphen) and {plain['lines']} not")
    return 0


if __name__ == "__main__":
    sys.exit(main())
