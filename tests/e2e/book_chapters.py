#!/usr/bin/env python3
"""End-to-end test of how tools/check-books.py compares the chapters of a book.

The script compares how bn-bundle imported each document of a book's spine with
Python's reading of the book, and makes bn-pages walk the first short chapters.
This test runs the script on a generated book whose documents end in each
possible way. It then replaces each of the two tools with a stand-in that
reports something wrong, which the script must detect.

usage: book_chapters.py CHECK_BOOKS BN_ZIP BN_XML BN_EPUB BN_CSS BN_PNG BN_GIF BN_JPEG BN_BUNDLE BN_PAGES WORK_DIR
"""

from __future__ import annotations

import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from document_count import write_book, xhtml  # noqa: E402
from support import Failure, expect, run  # noqa: E402

# Three blocks, of 16, 17, and 6 characters.
WHOLE = xhtml("<p>First paragraph.</p>\n<p>Second paragraph.</p>\n<p>Third.</p>\n")
# One block of 5 characters, and then an element with the same attribute twice,
# which the parser does not repair.
BROKEN = (b'<?xml version="1.0" encoding="UTF-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head>\n'
          b'<body><p>Kept.</p>\n<p a="1" a="2">Never read.</p></body></html>\n')
NOTHING = b"This was never a document of any kind.\n"

# The lines that the script prints about the chapters. Each of the four
# paragraphs is one line of text, and each chapter is one page.
EXPECTED = [
    "The documents of their spines, imported: 1 whole, 1 cut-short, 2 refused, 1 no-document, by the tool and by "
    "Python alike; the chapters have 4 blocks and 44 characters.",
    "bn-pages walked 2 of the chapters, in 2 pages of 4 lines: it reached every page three ways, and all three "
    "agree.",
]


def stand_in_program(path: Path, program: str) -> str:
    """Writes the Python program `program` as a tool that this system can start,
    and returns the tool's path."""
    if os.name == "nt":
        # Windows starts a .cmd file with its command interpreter, which then
        # runs the Python program.
        script = path.with_suffix(".py")
        script.write_text(program, encoding="utf-8")
        launcher = path.with_suffix(".cmd")
        launcher.write_text(f'@"{sys.executable}" "{script}" %*\n', encoding="utf-8")
        return str(launcher)
    path.write_text(f"#!{sys.executable}\n{program}", encoding="utf-8")
    path.chmod(0o755)
    return str(path)


def stand_in(path: Path, tool: str, pattern: str, replacement: str | None) -> str:
    """Writes a stand-in that runs `tool` and edits each line of its output that
    `pattern` matches. The stand-in replaces the first match with `replacement`,
    or removes the line if `replacement` is None. Like `tool | sed`, it always
    exits with 0."""
    change = "continue" if replacement is None else f"line = re.sub({pattern!r}, {replacement!r}, line, count=1)"
    program = "\n".join([
        "import re",
        "import subprocess",
        "import sys",
        f"ran = subprocess.run([{tool!r}] + sys.argv[1:], stdout=subprocess.PIPE, check=False)",
        "for line in ran.stdout.decode('utf-8', 'surrogateescape').splitlines(keepends=True):",
        f"    if re.search({pattern!r}, line):",
        f"        {change}",
        "    sys.stdout.buffer.write(line.encode('utf-8', 'surrogateescape'))",
        ""])
    return stand_in_program(path, program)


def main() -> int:
    if len(sys.argv) != 12:
        print(__doc__, file=sys.stderr)
        return 2
    script, zip_tool, xml_tool, epub, css, png, gif, jpeg, bundle, pages = sys.argv[1:11]
    work = Path(sys.argv[11])
    shutil.rmtree(work, ignore_errors=True)
    books = work / "books"
    books.mkdir(parents=True)

    def check(bundle_tool: str, pages_tool: str) -> tuple[int, list[str]]:
        ran = run(sys.executable, "-I", script, "--zip", zip_tool, "--xml", xml_tool, "--epub", epub, "--css", css,
                  "--png", png, "--gif", gif, "--jpeg", jpeg, "--bundle", bundle_tool, "--pages", pages_tool, books)
        return ran.returncode, (ran.stdout + ran.stderr).decode("utf-8", "replace").splitlines()

    try:
        page = "application/xhtml+xml"
        write_book(books / "five-ways.epub", "Five Ways",
                   [("whole", "whole.xhtml", page), ("broken", "broken.xhtml", page), ("nothing", "nothing.xhtml", page),
                    ("plate", "plate.bin", "image/jpeg"), ("gone", "gone.xhtml", page)],
                   ["whole", "broken", "nothing", "plate", "gone"],
                   {"whole.xhtml": WHOLE, "broken.xhtml": BROKEN, "nothing.xhtml": NOTHING, "plate.bin": b"not read"})

        code, said = check(bundle, pages)
        expect(code == 0, "check-books.py exited with " + str(code) + ":\n" + "\n".join(said))
        got = [line for line in said if line.startswith("The documents of their spines, imported") or
               line.startswith("bn-pages walked ")]
        expect(got == EXPECTED, "for the book's chapters, check-books.py printed:\n" + "\n".join(got) +
               "\nand should print:\n" + "\n".join(EXPECTED))

        wrong = [
            ("a chapter that is whole said to be cut short",
             stand_in(work / "bundle-1", bundle, r"^chapter 0 whole reason=none", "chapter 0 cut-short reason=not-XML"),
             pages, "bn-bundle import: chapter 0 (OPS/whole.xhtml) is cut-short"),
            ("a chapter cut short said to be whole",
             stand_in(work / "bundle-2", bundle, r"^chapter 1 cut-short reason=not-XML", "chapter 1 whole reason=none"),
             pages, "bn-bundle import: chapter 1 (OPS/broken.xhtml) is whole"),
            ("a picture said to be refused",
             stand_in(work / "bundle-3", bundle, r"^chapter 3 no-document reason=none", "chapter 3 refused reason=no-file"),
             pages, "bn-bundle import: chapter 3 (OPS/plate.bin) is refused"),
            ("a file the book has not said to be no document",
             stand_in(work / "bundle-4", bundle, r"^chapter 4 refused reason=no-file", "chapter 4 no-document reason=none"),
             pages, "bn-bundle import: chapter 4 "),
            ("a chapter of another document",
             stand_in(work / "bundle-5", bundle, r"path=OPS/whole\.xhtml$", "path=OPS/broken.xhtml"),
             pages, "bn-bundle import: chapter 0 is from 'OPS/broken.xhtml'"),
            ("a chapter left out of what importing prints",
             stand_in(work / "bundle-6", bundle, r"^chapter 2 ", None),
             pages, "bn-bundle import: 4 chapters, and the book's spine has 5 items"),
            ("pages that do not agree",
             bundle, stand_in(work / "pages-1", pages, r": all agree with the pages$", ": 1 of them differ"),
             "bn-pages walk 0: its last lines are"),
            ("a chapter read with a block more than was imported",
             bundle, stand_in(work / "pages-2", pages, r", blocks 3, ", ", blocks 4, "),
             "bn-pages walk 0: 1 chapters of 4 blocks and 39 characters; the import reported 1 of 3 blocks and 39"),
            ("a walk that printed nothing",
             bundle, stand_in(work / "pages-3", pages, r"", None), "bn-pages walk 0: exited with 0"),
        ]
        for what, bundle_tool, pages_tool, wanted in wrong:
            code, said = check(bundle_tool, pages_tool)
            found = [line for line in said if line.startswith("DIFFERENT") and wanted in line]
            expect(code == 1 and found, f"with {what}, check-books.py exited with {code} and did not report it "
                   f"({wanted!r}):\n" + "\n".join(said))
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"check-books.py reports how the 5 documents of a spine were imported as chapters, and detects each of "
          f"{len(wrong)} wrong results that a tool reports for them.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
