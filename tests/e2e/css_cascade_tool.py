#!/usr/bin/env python3
"""End-to-end check of `bn-css cascade`, and through it of the table of rules and the cascade, run by CTest.

The unit tests state what the cascade should produce for style sheets and
documents written for them. This test compares, line for line, what the
tool produces for a document with what a second implementation of the same
thing produces (`cascade_lines` in reference/css_cascade.py), which shares
none of its code.

They are compared on style sheets and documents written here, on randomly
generated ones, and on a document read out of an EPUB.
tools/check-books.py compares them on real books.

usage: css_cascade_tool.py BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from reference.css import checksum, known_families  # noqa: E402
from reference.css_cascade import cascade_lines  # noqa: E402
from support import Failure, expect  # noqa: E402

# ---- What the test makes.

SHEET = rb"""body { margin: 0 5%; font-family: Georgia, "Times New Roman", serif }
h1, h2 { text-align: center; page-break-before: always; margin: 2em 0 1em; font-weight: bold }
p { text-indent: 1.5em; margin: 0 }
h2 + p, p.first, blockquote > p { text-indent: 0 }
p.first::first-letter, .drop::first-letter { float: left; font-size: 3em; line-height: 1 }
div.note p, div.note li > p { margin-left: 2em !important; font-size: 0.9em }
#end, p#end.first { text-align: right; margin-left: 0 }
.i { font-style: italic } .b.i { font-weight: bold } .I { text-decoration: underline }
section[epub|type~="dedication"] > p, [hidden], a[href^='#'] { text-align: center; display: none }
[lang|=en] i, [title$="s" i], [ *|type = "note" ] p { vertical-align: super }
hgroup > h2 + p + p, hgroup > h2 + p + p + p, tr + tr td, td + td { font-variant: small-caps }
ol > li + li > p, div div div > p, * + blockquote { margin-top: 1em; margin-top: 2em; padding: 1px 2px }
a > b c, a > b > c d { width: 50%; height: auto }
q::before, q::after { content: ""; font-style: italic } blockquote, q.inner { quotes: none } .I:after { content: close-quote }
p.first::before, i::after { content: open-quote; text-indent: 0 } q { content: none; quotes: auto }
li:first-child > p:first-child, tr:first-child td, td:first-child { letter-spacing: 1px } blockquote p:first-child { top: 0 }
.first { visibility: hidden } p.drop { visibility: visible } h2 { opacity: 0 } [title] { opacity: .5 }
:first-child + p { bottom: 1px } body:first-child, html:first-child { position: relative }
"""

SECOND_SHEET = rb"""p { text-indent: 3em; text-align: left !important } q::before { content: open-quote !important }
.first { text-indent: 2em; float: right }
h2 + p { line-height: 1.2 }
div.note p { margin-left: 3em !important }
* { break-inside: avoid }
"""

DOCUMENT = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en-GB" lang="en-GB">
<head><title>A document</title><style>p { text-indent: 9em }</style></head>
<body class="b i">
<section epub:type="frontmatter dedication"><p>For A.</p><P CLASS="first">Not a class.</P></section>
<hgroup><h2>One</h2><p>and</p><p>a half</p><p>more</p><p>and more</p><p>and yet more</p></hgroup>
<h2 title="Headings">One</h2>
text between
<p style="margin-top: 1em; text-indent: 4em; margin-left: 9em">It began.</p>
<p class="first  drop\tI" id="start">And went <i class="i">on</i>, <a href="#end" hidden="">there</a>&nbsp;.</p>
<p style="content: open-quote; quotes: none">She said <q>this, <q class="inner">and that</q></q>.</p>
<div class="note" title="NOTES"><p>One.</p><ol><li><p>Two.</p></li><li epub:type="note"><p>Three.</p></li></ol>
<div><div><p>Deep.</p></div></div></div>
<blockquote><p>Said.</p></blockquote><blockquote o:type="note" xmlns:o="o"><p class="first">Again.</p></blockquote>
<table><tr><td>a</td><td>b</td></tr><tr><td>c</td><td>d</td></tr></table>
<a><b><x><b><c><y><c><d/></c></y></c></b></x></b></a>
<p style="/* a */ margin-top: 3em; text-/* b; c */indent: 1em; float: left /* d">Comments.</p>
<p class="first" id="end" style="float: none !important; text-align: justify">The end. café</p>
</body>
</html>
""".encode()


def random_sheet(rng: random.Random) -> bytes:
    def part() -> str:
        text = rng.choice(["div", "p", "span", "h2", "i", "*", "", "", ""])
        text += "".join("." + rng.choice("abc") for _ in range(rng.choice([0, 0, 1, 1, 2])))
        if rng.random() < 0.15:
            text += "#" + rng.choice("xy")
        if rng.random() < 0.2:
            text += rng.choice(["[lang]", "[lang|=en]", "[title~=w]", "[k^=a]", "[k$=b i]", "[*|k*=c]", "[title='']",
                                "[o|k]", "[k=AB i]"])
        if rng.random() < 0.12:
            text += ":first-child"
        return text or "*"

    lines = []
    for _ in range(rng.randrange(1, 15)):
        selectors = []
        for _ in range(rng.randrange(1, 4)):
            text = part()
            for _ in range(rng.choice([0, 0, 1, 1, 2, 3])):
                text += rng.choice([" ", " > ", " + ", " ", " + "]) + part()
            pseudo = rng.choice(["::first-letter", "::before", ":after", "::after"]) if rng.random() < 0.12 else ""
            selectors.append(text + pseudo)
        declarations = "; ".join(rng.choice(["float: left", "float: right", "width: 1px", "width: 2em", "margin: 0 1px",
                                             "text-indent: 0", "font-family: A, \"b c\"", "font-family: serif",
                                             "font-family: \"Trade Gothic LT Std\", Georgia",
                                             "list-style-type: none", "list-style: square inside",
                                             "border: 1px solid", "border-top: none", "border-width: 0 2px",
                                             "border-bottom-style: dotted",
                                             "list-style-type: lower-latin",
                                             "font: italic 1em/1.2 Foo, 'Courier New'", "font-family: Monotype Corsiva",
                                             "height: 50%", "font: italic 1em/1.5 x", "color: red",
                                             "content: open-quote", "content: no-close-quote", "content: ''",
                                             "content: none", "content: inherit", "quotes: none", "quotes: auto",
                                             "visibility: hidden", "visibility: visible", "opacity: 0",
                                             "opacity: 0.5"]) +
                                 (" !important" if rng.random() < 0.15 else "") for _ in range(rng.randrange(1, 5)))
        lines.append(", ".join(selectors) + " { " + declarations + " }")
    return "\n".join(lines).encode()


def random_document(rng: random.Random) -> bytes:
    def element(depth: int) -> str:
        name = rng.choice(["div", "p", "span", "h2", "i", "DIV", "q"])
        text = "<" + name
        if rng.random() < 0.5:
            text += " class='" + rng.choice(["a", "b", "c", "a b", "c  a", "b c a", ""]) + "'"
        if rng.random() < 0.2:
            text += " id='" + rng.choice("xyz") + "'"
        if rng.random() < 0.2:
            text += " " + rng.choice(["lang='en'", "lang='en-GB'", "title='v w'", "k='ab'", "o:k='xcB'", "title=''"])
        if rng.random() < 0.15:
            text += " style='" + rng.choice(["float: none", "width: 3px !important", "margin-top: 5px; height: 1px",
                                             "content: close-quote; quotes: none", "/* a */ float: right; /**/",
                                             "margin/* b; */-left: 1em; width: 1px /* c", "/* float: left */",
                                             "font-family: \"q\"; color: red", "font-family: Arial-R, serif",
                                             "font-family: &quot;a, lekton&quot;, Times"]) + "'"
        text += ">"
        for _ in range(rng.choice([0, 0, 1, 2, 3, 4]) if depth < 6 else 0):
            text += element(depth + 1) + rng.choice(["", "", " words "])
        return text + "</" + name + ">"

    return ("<r xmlns:o='o'>" + "".join(element(1) for _ in range(rng.randrange(1, 5))) + "</r>").encode()


def compare(tool: str, work: Path, sheets: list[bytes], document: bytes, what: str, known: list) -> int:
    """Runs `bn-css cascade` on the document and the sheets; returns how many lines agreed."""
    names = []
    for index, sheet in enumerate(sheets):
        names.append(str(work / f"sheet-{index}.css"))
        Path(names[-1]).write_bytes(sheet)
    (work / "document.xhtml").write_bytes(document)
    result = subprocess.run([tool, "cascade", str(work / "document.xhtml")] + names, capture_output=True, check=False)
    expect(result.returncode == 0, f"{what}: bn-css exited with {result.returncode}: {result.stderr!r}")
    got = result.stdout.split(b"\n")
    expect(got[-1] == b"", f"{what}: bn-css does not end its last line with a newline")
    got.pop()
    expected, _ = cascade_lines(sheets, document, known)
    for number, (mine, theirs) in enumerate(zip(got, expected)):
        if mine != theirs:
            raise Failure(f"{what}: bn-css prints line {number + 1} as {mine!r}, "
                          f"the second computation has {theirs!r}; "
                          f"the element is {[line for line in got[:number + 1] if line.startswith(b'<')][-1:]!r}")
    expect(len(got) == len(expected),
           f"{what}: bn-css prints {len(got)} lines, the second computation has {len(expected)}")
    return len(got)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        known = known_families(tool)
        # The document with one sheet, with two in either order, with the same one twice, and with none.
        lines = 0
        for what, sheets in (("one sheet", [SHEET]), ("two sheets", [SHEET, SECOND_SHEET]),
                             ("two sheets, the other way", [SECOND_SHEET, SHEET]),
                             ("a sheet given twice", [SHEET, SECOND_SHEET, SHEET]), ("no sheet", [])):
            lines += compare(tool, work, sheets, DOCUMENT, what, known)
        expected, elements = cascade_lines([SHEET, SECOND_SHEET], DOCUMENT, known)
        styled = sum(1 for line in expected if line[:2] in (b"P ", b"F "))
        expect(elements >= 50 and styled > 200, f"only {elements} elements and {styled} things set: not much of a test")
        # The test's own implementation does not simply agree with everything: what it produces for a few elements is
        # known.
        text = b"\n".join(expected).decode("latin-1")
        expect("< p\nP line-height: 1.2\nP text-align: left\nP text-indent: 4em\nP margin-top: 1em\nP margin-right: 0px\n"
               "P margin-bottom: 0px\nP margin-left: 9em\nP break-inside: avoid\n>" in text,
               "the paragraph after the heading does not have the expected styles")
        expect("< d\nP break-inside: avoid\nP width: 50%\nP height: auto\n>" not in text and
               text.count("P width: 50%") == 2, "`a > b c` and `a > b > c d` do not match the elements they should")

        # Randomly generated style sheets and documents.
        rng = random.Random(20261116)
        rounds = 0
        for _ in range(120):
            sheets = [random_sheet(rng) for _ in range(rng.randrange(1, 4))]
            for _ in range(2):
                lines += compare(tool, work, sheets, random_document(rng), f"made at random (round {rounds})", known)
                rounds += 1

        # The --sum line, in place of all the lines.
        result = subprocess.run([tool, "cascade", "--sum", str(work / "document.xhtml"), str(work / "sheet-0.css")],
                                capture_output=True, check=False)
        last_sheets = [(work / "sheet-0.css").read_bytes()]
        last_document = (work / "document.xhtml").read_bytes()
        expected, elements = cascade_lines(last_sheets, last_document, known)
        said = result.stdout.decode().split()
        expect(result.returncode == 0 and said[:4] == ["cascade", f"{checksum(expected):08x}", f"elements={elements}",
                                                       f"lines={len(expected)}"],
               f"--sum: bn-css prints {result.stdout!r}; the second computation has {checksum(expected):08x}, "
               f"{elements} elements, {len(expected)} lines")
        figures = dict(item.split("=") for item in said[4:])
        expect(set(figures) == {"table_bytes", "nodes", "level_bytes", "left_out", "too_deep", "too_many_classes",
                                "too_many_tests", "most_work"} and figures["left_out"] == "0" and
               figures["too_deep"] == "0" and figures["too_many_tests"] == "0",
               f"--sum: the figures are {figures}")

        # In an EPUB: the sheets and the document read out of the ZIP file.
        book = work / "book.epub"
        with zipfile.ZipFile(book, "w") as archive:
            archive.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
            archive.writestr("OEBPS/css/book.css", SHEET, zipfile.ZIP_DEFLATED)
            archive.writestr("OEBPS/css/more.css", SECOND_SHEET, zipfile.ZIP_STORED)
            archive.writestr("OEBPS/text/one.xhtml", DOCUMENT, zipfile.ZIP_DEFLATED)
        result = subprocess.run([tool, "cascade", "--in", str(book), "OEBPS/text/one.xhtml", "OEBPS/css/book.css",
                                 "OEBPS/css/more.css"], capture_output=True, check=False)
        expected, _ = cascade_lines([SHEET, SECOND_SHEET], DOCUMENT, known)
        expect(result.returncode == 0 and result.stdout.split(b"\n")[:-1] == expected,
               f"book.epub: bn-css prints other lines than the second computation; it exited with "
               f"{result.returncode}, {result.stderr!r}")

        # The tool rejects what it cannot read, and reports an error.
        for what, arguments in (("a missing document", ["cascade", str(work / "none.xhtml")]),
                                ("a missing sheet", ["cascade", str(work / "document.xhtml"), str(work / "none.css")]),
                                ("a missing book", ["cascade", "--in", str(work / "none.epub"), "a"]),
                                ("an entry the book has not got", ["cascade", "--in", str(book), "OEBPS/none.xhtml"]),
                                ("a document that is not XML", ["cascade", str(work / "sheet-0.css")])):
            result = subprocess.run([tool] + arguments, capture_output=True, check=False)
            expect(result.returncode == 1 and result.stderr.startswith(b"error: "), f"{what} should be rejected")
        expect(subprocess.run([tool, "cascade"], capture_output=True, check=False).returncode == 2,
               "no document should be rejected")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-css cascade agrees with the second computation: {lines} lines of 5 pairings and {rounds} made at "
          "random, a sum and a book")
    return 0


if __name__ == "__main__":
    sys.exit(main())
