#!/usr/bin/env python3
"""End-to-end check of what tools/check-books.py makes of what it cannot compare, run by CTest.

Python's reading of a document finds cells and pictures that a style sheet
hides, and that a chapter rightly lacks, so the script counts what a
chapter lacks and the chapters whose cells it did not compare, and a count
fails nothing by itself. A file named NOT-COMPARED beside the books states
those counts, and then a count that differs fails. This test checks that:

  - on a book generated here, with a table and three pictures, of which one
    cell is empty and one picture is hidden, the script passes where the
    file states those two;
  - with a bn-bundle that imports a chapter with one thing wrong (a cell
    that is a header cell, or is in another row, column or table, or spans
    one column where the book has two, or is lost; every cell lost; a
    picture lost), the script fails, and names the count that differs;
  - without the file, the same wrong chapter is only counted;
  - a file that states a count that the book does not have, or that has a
    line that states nothing, fails.

And it checks which books the script says that an X4 refuses: one whose
package lists more files than an X4's memory holds, and not the book above.
The script passes both, and fails where bn-bundle ends in any other way
with an X4's memory.

usage: book_counts.py CHECK_BOOKS BN_ZIP BN_XML BN_EPUB BN_CSS BN_PNG BN_GIF BN_JPEG BN_BUNDLE BN_PAGES WORK_DIR
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from book_chapters import stand_in_program  # noqa: E402
from document_count import write_book, xhtml  # noqa: E402
from support import Failure, expect, run  # noqa: E402

PAGE = "application/xhtml+xml"
# Six cells, one of them empty, and three pictures, one of them hidden.
DOCUMENT = xhtml(
    "<p>Before the table.</p>\n"
    "<table>\n"
    "<tr><td>One</td><td>Two</td></tr>\n"
    "<tr><td>Three</td><td>Four</td></tr>\n"
    '<tr><td colspan="2">Five</td></tr>\n'
    "<tr><td>Six</td><td></td></tr>\n"
    "</table>\n"
    '<p><img src="a.bin" alt=""/></p>\n'
    '<p>With text <img src="b.bin" alt=""/></p>\n'
    '<p class="gone"><img src="b.bin" alt=""/></p>\n',
    head="<title>None of this is text</title><style>.gone { display: none }</style>")
RIGHT = "# What the book's chapters lack.\n\n1  cells-not-written  table.epub\n1  pictures-not-written  table.epub\n"

# What an importer might get wrong: the document that would give its chapter, as pairs of what to replace and with
# what, and what the script must say.
WRONG_TABLE = "1 chapters-with-cells-not-compared, and NOT-COMPARED states 0"
WRONG = [
    ("a cell that is a header cell", [("<td>One</td>", "<th>One</th>")], WRONG_TABLE),
    ("a cell a row too low", [('<tr><td colspan="2">', '<tr></tr><tr><td colspan="2">')], WRONG_TABLE),
    ("a cell in another column", [("<td>Two</td>", "<td></td><td>Two</td>")], WRONG_TABLE),
    ("a cell in another table", [("<table>", "<table></table><table>")], WRONG_TABLE),
    ("a cell with another span", [(' colspan="2"', "")], WRONG_TABLE),
    ("a lost cell", [("<td>Four</td>", "<td></td>")], "2 cells-not-written, and NOT-COMPARED states 1"),
    ("every cell lost", [("table>", "div>"), ("tr>", "div>"), ("<td", "<p"), ("</td>", "</p>")],
     "7 cells-not-written, and NOT-COMPARED states 1"),
    ("a lost picture", [('<p><img src="a.bin" alt=""/></p>', "")], "2 pictures-not-written, and NOT-COMPARED states 1"),
]


def write_table_book(path: Path, document: bytes) -> None:
    write_book(path, "A Table", [("one", "one.xhtml", PAGE), ("a", "a.bin", "image/png"), ("b", "b.bin", "image/png")],
               ["one"], {"one.xhtml": document, "a.bin": b"not read", "b.bin": b"not read"})


def importer_of(path: Path, bundle: str, book: Path) -> str:
    """A bn-bundle that imports the chapters of `book` whatever book it is given, and does everything else as the
    real one does. So it leaves a bundle whose chapters are wrong in the way that `book` differs."""
    return stand_in_program(path, "\n".join([
        "import subprocess",
        "import sys",
        "arguments = sys.argv[1:]",
        "if arguments[0] == 'import':",
        f"    arguments[1] = {str(book)!r}",
        f"    made = subprocess.run([{bundle!r}, 'make', *arguments[1:3]], stdout=subprocess.DEVNULL, check=False)",
        "    if made.returncode != 0:",
        "        sys.exit(made.returncode)",
        f"sys.exit(subprocess.run([{bundle!r}, *arguments], check=False).returncode)",
        ""]))


def main() -> int:
    if len(sys.argv) != 12:
        print(__doc__, file=sys.stderr)
        return 2
    script, zip_tool, xml_tool, epub, css, png, gif, jpeg, bundle, pages = sys.argv[1:11]
    work = Path(sys.argv[11]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    books = work / "books"
    books.mkdir(parents=True)
    stated = books / "NOT-COMPARED"

    def check(bundle_tool: str, folder: Path = books) -> tuple[int, str]:
        ran = run(sys.executable, "-I", script, "--zip", zip_tool, "--xml", xml_tool, "--epub", epub, "--css", css,
                  "--png", png, "--gif", gif, "--jpeg", jpeg, "--bundle", bundle_tool, "--pages", pages, folder)
        return ran.returncode, (ran.stdout + ran.stderr).decode("utf-8", "replace")

    def must(what: str, code: int, words: list[str], result: tuple[int, str]) -> None:
        expect(result[0] == code and all(some in result[1] for some in words),
               f"with {what}, check-books.py exited with {result[0]}, and it should exit with {code} and print {words}:\n"
               f"{result[1]}")

    try:
        write_table_book(books / "table.epub", DOCUMENT)
        fits = "refuses 0 of the books whose bundles were made."
        stated.write_text(RIGHT, encoding="utf-8")
        must("the counts that the book has", 0, ["1 of the 1 books that NOT-COMPARED covers have the counts", fits],
             check(bundle))
        importers = []
        for number, (what, changes, words) in enumerate(WRONG):
            document = DOCUMENT.decode()
            for before, after in changes:
                expect(before in document, f"for {what}, the document has no {before}")
                document = document.replace(before, after)
            write_table_book(work / f"wrong-{number}.epub", document.encode())
            importers.append(importer_of(work / f"bundle-{number}", bundle, work / f"wrong-{number}.epub"))
            must(what, 1, ["DIFFERENT  ", words], check(importers[-1]))
        stated.unlink()
        for number, count in ((0, "1 chapters not compared"), (len(WRONG) - 1, "2 that Python finds are not written")):
            must(f"{WRONG[number][0]} and no NOT-COMPARED", 0, [count, "agree about every book"], check(importers[number]))

        for what, text, words in (
                ("a count left out", RIGHT.replace("1  cells-not-written  table.epub\n", ""),
                 "1 cells-not-written, and NOT-COMPARED states 0"),
                ("a count that is too high", RIGHT.replace("1  pictures", "2  pictures"),
                 "1 pictures-not-written, and NOT-COMPARED states 2"),
                ("a count that the script does not make", RIGHT + "1  cells  table.epub\n", "MISSTATED  "),
                ("a book that is not there", RIGHT + "1  cells-not-written  chair.epub\n", "names a book that is not there"),
                ("a count stated twice", RIGHT + "1  cells-not-written  table.epub\n", "names a count twice")):
            stated.write_text(text, encoding="utf-8")
            must(f"{what} in NOT-COMPARED", 1, [words], check(bundle))

        # A book that lists more files than an X4's memory holds, of which it has only one.
        large = work / "large"
        large.mkdir()
        write_book(large / "many-files.epub", "Many Files",
                   [("one", "one.xhtml", PAGE)] + [(f"p{n}", f"p{n}.png", "image/png") for n in range(3300)], ["one"],
                   {"one.xhtml": xhtml("<p>One.</p>")})
        must("a book of many files", 0, ["refuses 1 of the books", "many-files.epub", "agree about every book"],
             check(bundle, large))
        failing = stand_in_program(work / "bundle-x4", "\n".join([
            "import os",
            "import subprocess",
            "import sys",
            "if os.environ.get('BN_DEVICE') == 'x4':",
            "    sys.exit('error: the book: unreadable')",
            f"sys.exit(subprocess.run([{bundle!r}, *sys.argv[1:]], check=False).returncode)",
            ""]))
        must("a tool that fails with an X4's memory", 1, ["DIFFERENT  ", "bn-bundle make with the memory of an X4: exited"],
             check(failing, large))
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"check-books.py detects each of {len(WRONG)} faults in a chapter's cells and pictures by the counts that "
          "NOT-COMPARED states, and lists the book that an X4 refuses.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
