#!/usr/bin/env python3
"""End-to-end check of `bn-bundle`, run by CTest.

The tool builds a book's bundle with the code that the firmware builds it
with (epub/book_bundle.h, epub/bundle.h). This test reads the bundle's
bytes a second way, at the offsets that the format defines and with none
of that code, and compares what they hold with Python's reading of the
book with zipfile and ElementTree (both in reference/bundle.py):

  - the header page: the EPUB's size, when it was written, the checksum of
    its ZIP directory, the checksum of its package (as
    reference/package.py computes it), how many documents, pictures and entries the book has,
    and what was amiss;
  - the strings: the title, the author, the language and the identifier;
  - the spine: for each document, where its file is in the EPUB according
    to zipfile, what kind it is, and whether the spine marks it linear;
  - the pictures: the same for each of the manifest's pictures, in the
    manifest's order, with the cover marked;
  - the contents: every entry of the table of contents that the book is
    read by;
  - that the file is laid out as a new bundle is: the tables one after
    another, each with the checksum that the header gives for it, two
    slots that pass their own checksums, every chapter not imported, and
    nothing after them.

Then `bn-bundle info` must print, line for line, what this reading found.

tools/check-books.py makes the same comparison on real books, with its own
reading of their tables of contents.

usage: bundle_tool.py BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
from reference.bundle import (  # noqa: E402
    CONTENTS_NOT_WHOLE, COVER, IN_RUN, PRESENT, book_says, info_lines, read_bundle)
from reference.package import toc_lines  # noqa: E402
from support import Failure, environment_with, expect, run  # noqa: E402

# The time that the test passes to the tool as the time the EPUB was
# written, so that the tool makes the same bundle whenever it runs.
WRITTEN = 1_795_000_000


def compare(tool: str, book: Path, made: Path, contents: list[tuple] | None, contents_whole: bool) -> list[str]:
    """Makes the bundle of `book` at `made` with the tool, and returns where it differs from the book.

    `contents` holds the entries of the table of contents that the book is
    read by, each as its depth, the document it points into or None, its
    fragment and its label (the last two as bytes). `contents_whole` is
    whether those entries are the whole of the book's table.
    """
    ran = run(tool, "make", book, made, "--written", WRITTEN)
    if ran.returncode != 0:
        return [f"bn-bundle make ended with {ran.returncode}: {ran.stderr[-160:]!r}"]
    try:
        bundle = read_bundle(made.read_bytes())
        expected = book_says(book)
    except Failure as failure:
        return [f"bn-bundle make: {failure}"]
    except Exception as error:  # Whatever a book can do to a parser.
        return [f"bn-bundle: Python could not read the book or its bundle: {error!r}"]
    problems = []
    for what in ("epub_bytes", "epub_directory", "package", "strings"):
        if bundle[what] != expected[what]:
            problems.append(f"bn-bundle make: {what} is {bundle[what]!r}, and the book has {expected[what]!r}")
    if bundle["epub_written"] != WRITTEN or bundle["made_by"] != b"bn-bundle":
        problems.append(f"bn-bundle make: written {bundle['epub_written']}, made by {bundle['made_by']!r}")
    if bundle["paths"] != expected["paths"]:
        problems.append(f"bn-bundle make: the paths table is {bundle['paths'][:60]!r}, and the book's is "
                        f"{expected['paths'][:60]!r}")
    for what in ("spine", "pictures"):
        if len(bundle[what]) != len(expected[what]):
            problems.append(f"bn-bundle make: {len(bundle[what])} records of the {what}, and the book has "
                            f"{len(expected[what])}")
            continue
        different = next((number for number, pair in enumerate(zip(bundle[what], expected[what])) if pair[0] != pair[1]),
                         None)
        if different is not None:
            problems.append(f"bn-bundle make: record {different} of the {what} is {bundle[what][different]}, and the "
                            f"book has {expected[what][different]}")
    if contents is not None:
        if bundle["contents"] != contents:
            different = next((number for number, pair in enumerate(zip(bundle["contents"], contents))
                              if pair[0] != pair[1]), min(len(bundle["contents"]), len(contents)))
            problems.append(f"bn-bundle make: {len(bundle['contents'])} entries of the contents and the book has "
                            f"{len(contents)}; entry {different} is {bundle['contents'][different:different + 1]} and "
                            f"{contents[different:different + 1]}")
        if bool(bundle["amiss"] & CONTENTS_NOT_WHOLE) == contents_whole:
            problems.append(f"bn-bundle make: amiss is {bundle['amiss']}, and the book's contents are "
                            f"{'whole' if contents_whole else 'not whole'}")
    said = run(tool, "info", made)
    lines = said.stdout.decode("utf-8", "replace").split("\n")[:-1]
    mine = info_lines(bundle)
    if said.returncode != 0 or lines != mine:
        different = next((number for number, pair in enumerate(zip(lines, mine)) if pair[0] != pair[1]),
                         min(len(lines), len(mine)))
        problems.append(f"bn-bundle info ended with {said.returncode}; line {different + 1} is "
                        f"{lines[different:different + 1]!r}, and the bundle's bytes say {mine[different:different + 1]!r}")
    return problems[:4]


# ---- The test ----

def contents_of(book: Path) -> tuple[list[tuple], bool]:
    """A made book's table of contents as compare() takes it, from the second reading of it."""
    table = toc_lines(book, None)
    if isinstance(table, str):
        return [], table == "no table of contents"
    entries = []
    for line in table[1:-2]:
        depth, document, fragment, label = line.split("\t", 3)
        entries.append((int(depth), None if document == "-" else int(document),
                        b"" if fragment == "-" else fragment.encode("utf-8"), label.encode("utf-8")))
    return entries, True


def picture_book(work: Path) -> Path:
    """A book with pictures of every kind, stored in the ZIP file in an order that differs from the manifest's: one
    listed twice in the manifest, one that the EPUB does not have, one whose name is percent-encoded, a cover named
    the EPUB 2 way, and two identifiers, of which the package names the second."""
    manifest = ['<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
                '<item id="one" href="text/one.xhtml" media-type="application/xhtml+xml"/>',
                '<item id="p1" href="img/a.jpg" media-type="image/jpeg"/>',
                '<item id="p2" href="img/b%20c.png" media-type="image/png"/>',
                '<item id="css" href="main.css" media-type="text/css"/>',
                '<item id="p3" href="img/a.jpg" media-type="image/jpeg"/>',
                '<item id="p4" href="img/gone.gif" media-type="image/gif"/>',
                '<item id="p5" href="img/drawing.svg" media-type="image/svg+xml"/>',
                '<item id="p6" href="img/misnamed.jpg" media-type="image/jpg"/>']
    manifest += [f'<item id="q{number}" href="img/q{number}.png" media-type="image/png"/>' for number in range(400)]
    package = ('<?xml version="1.0"?>\n<package xmlns="http://www.idpf.org/2007/opf" version="2.0" '
               'unique-identifier="uuid">\n<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">\n'
               "<dc:title>Pictures</dc:title><dc:language>en</dc:language>\n"
               '<dc:identifier id="isbn">9780000000002</dc:identifier>'
               '<dc:identifier id="uuid">  urn:uuid:0aa1\n  </dc:identifier>\n'
               '<meta name="cover" content="p5"/>\n</metadata>\n<manifest>\n' + "\n".join(manifest)
               + '\n</manifest>\n<spine toc="ncx"><itemref idref="one"/><itemref idref="p5" linear="no"/></spine>\n'
               "</package>\n")
    contents = ('<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>'
                '<navPoint><navLabel><text>One</text></navLabel><content src="text/one.xhtml#a%20place"/>'
                '<navPoint><navLabel><text>A   part\tof it</text></navLabel><content src="text/one.xhtml"/></navPoint>'
                "</navPoint><navPoint><navLabel><text>Elsewhere</text></navLabel>"
                '<content src="https://example.com/"/></navPoint></navMap></ncx>')
    files = {"OPS/toc.ncx": contents.encode(), "OPS/text/one.xhtml": b"<html/>", "OPS/main.css": b"p {}",
             "OPS/img/drawing.svg": b"<svg/>", "OPS/img/misnamed.jpg": b"6", "OPS/img/b c.png": b"2",
             "OPS/img/a.jpg": b"1"}
    for number in range(399, -1, -1):
        if number % 9 != 4:
            files[f"OPS/img/q{number}.png"] = b"picture %d" % number
    book = work / "pictures.epub"
    epub_tool.write_book(book, "OPS/content.opf", package, files, None)
    return book


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        books = epub_tool.books(work) + [picture_book(work)]
        records = 0
        for book in books:
            entries, whole = contents_of(book)
            made = work / (book.stem + ".bundle")
            problems = compare(tool, book, made, entries, whole)
            expect(not problems, f"{book.name}: " + "; ".join(problems))
            bundle = read_bundle(made.read_bytes())
            records += len(bundle["spine"]) + len(bundle["pictures"]) + len(bundle["contents"])

        # The bundle of the book of pictures holds what the book was written to hold.
        bundle = read_bundle((work / "pictures.bundle").read_bytes())
        expect(bundle["strings"] == [b"Pictures", b"", b"en", b"urn:uuid:0aa1"], "the picture book's strings: "
               f"{bundle['strings']!r}")
        pictures = bundle["pictures"]
        expect(len(pictures) == 406, f"the picture book's bundle has {len(pictures)} pictures")
        expect([file[7:] for file in pictures[:6]] == [(4, PRESENT), (5, PRESENT), (0, 0), (0, 0), (7, PRESENT | COVER),
                                                      (4, PRESENT)],
               f"the picture book's first pictures: {pictures[:6]}")
        expect(sum(1 for file in pictures[6:] if file[8] & PRESENT) == 400 - 44, "the wrong number of the picture "
               "book's other pictures are present")
        expect([file[7:] for file in bundle["spine"]] == [(1, IN_RUN | PRESENT), (7, PRESENT)],
               f"the picture book's spine: {bundle['spine']}")
        expect(bundle["contents"] == [(0, 0, b"a place", b"One"), (1, 0, b"", b"A part of it"), (0, None, b"", b"Elsewhere")],
               f"the picture book's contents: {bundle['contents']}")
        said = run(tool, "make", work / "pictures.epub", work / "again.bundle", "--written", WRITTEN).stdout.decode()
        expect("pictures=406 pictures_present=360 contents=3 passes=3 amiss=0" in said, "bn-bundle make prints a "
               f"different summary: {said!r}")
        expect((work / "again.bundle").read_bytes() == (work / "pictures.bundle").read_bytes(),
               "bn-bundle make makes a different bundle from the same book the second time")

        # A book whose table of contents is not a table: the header records that.
        bundle = read_bundle((work / "old-style.bundle").read_bytes())
        expect(bundle["amiss"] == CONTENTS_NOT_WHOLE and not bundle["contents"], f"old-style.epub: amiss {bundle['amiss']}")

        # Without --written, the time is the file's modification time.
        os.utime(books[0], (1_700_000_000, 1_700_000_123))
        ran = run(tool, "make", books[0], work / "timed.bundle")
        expect(ran.returncode == 0, f"bn-bundle make without --written exited with {ran.returncode}")
        expect(read_bundle((work / "timed.bundle").read_bytes())["epub_written"] == 1_700_000_123, "the bundle does "
               "not record the file's modification time")

        # A file that is not a book, and files that are not bundles.
        (work / "not-a-book.epub").write_bytes(b"not a ZIP file at all")
        ran = run(tool, "make", work / "not-a-book.epub", work / "none.bundle")
        expect(ran.returncode == 1 and b"error: " in ran.stderr, f"a file that is not a book: {ran.returncode} "
               f"{ran.stderr!r}")
        ran = run(tool, "info", books[0])
        expect(ran.returncode == 1 and b"not a bundle" in ran.stderr, f"bn-bundle info of an EPUB: {ran.returncode} "
               f"{ran.stderr!r}")
        spoiled = bytearray((work / "pictures.bundle").read_bytes())
        spoiled[4096 + 40] ^= 0x01  # In the spine's table.
        (work / "spoiled.bundle").write_bytes(spoiled)
        ran = run(tool, "info", work / "spoiled.bundle")
        expect(ran.returncode == 1 and ran.stdout.endswith(b"tables: ok damaged ok ok ok\n"),
               f"bn-bundle info of a bundle with a damaged table: {ran.returncode} {ran.stdout[-60:]!r}")
        ran = run(tool, "make", books[0])
        expect(ran.returncode == 2 and b"usage: " in ran.stderr, f"too few arguments: {ran.returncode}")

        # The tool rejects a book whose package needs more memory than an X4's
        # importer provides where BN_DEVICE names an X4, and makes its bundle
        # where BN_DEVICE names a T5, either A4 or a Metalio E-Ink 4, or is
        # unset.
        package, files = epub_tool.novel(2111, "3.0")
        epub_tool.write_book(work / "more-than-an-x4.epub", "OEBPS/content.opf", package, files, None)
        for device, made in (("x4", False), ("t5", True), ("a4", True), ("a4lite", True), ("metalio4", True),
                             (None, True)):
            bundle = work / f"more-than-an-x4-{device}.bundle"
            ran = run(tool, "make", work / "more-than-an-x4.epub", bundle,
                      env=environment_with({"BN_DEVICE": device}) if device else None)
            if made:
                expect(ran.returncode == 0 and bundle.exists(), f"bn-bundle make with BN_DEVICE={device}: "
                       f"{ran.stderr!r}")
            else:
                expect(ran.returncode == 1 and b"no memory" in ran.stderr and not bundle.exists(),
                       f"bn-bundle make with BN_DEVICE={device}: {ran.returncode} {ran.stderr!r}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-bundle and Python agree on {len(books)} books: {records} records of their spines, their pictures "
          "and their contents.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
