#!/usr/bin/env python3
"""End-to-end check of the book check, run by CTest.

The book check (checks/book_check.h) is what a device runs to find out
whether it can read the books on its card. Here the desktop application
runs it over a folder that stands for the card, and the test compares what
it reports with tools that share none of its code path: `bn-zip check`,
`bn-xml book`, `bn-epub info` and `bn-css sheets --spine` on each of the
same files, and Python's zipfile module. For each book, the application
should report the same entries, the same bytes and the same number of
storage reads as bn-zip; the same XML events as bn-xml; the same
checksums of the package and the table of contents, in the same number of
reads, as bn-epub; and, for the sheets its documents ask for, the same
checksum, the same table of rules and the same number of reads as bn-css.
Those tools are how a run on a device is compared with the desktop. The
test also computes that checksum itself, from what it put in each
chapter's head. A brief check of the same card should report the same
packages and tables of contents, read no book through, and find no
sheets. On a second card are books with a document that stops the parser,
that the ZIP reader cannot open, or that has a tag longer than the parser
has room for, and the check should report the same of their XML as bn-xml.

usage: book_check.py APP BN_TRACE BN_ZIP BN_XML BN_EPUB BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import sys
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from support import Failure, expect, log_lines, run, run_application  # noqa: E402

WORDS = ["the ", "reader ", "turned ", "a ", "page, ", "and ", "then ", "another; ", "night ", "fell ", "quietly.\n"]


def text(size: int, seed: int) -> bytes:
    """Bytes that compress well."""
    rng = random.Random(seed)
    out = bytearray()
    while len(out) < size:
        out += rng.choice(WORDS).encode()
    return bytes(out[:size])


def noise(size: int, seed: int) -> bytes:
    """Bytes that do not compress at all."""
    return random.Random(seed).getrandbits(8 * size).to_bytes(size, "little")


def xhtml(size: int, seed: int, head: str = "") -> bytes:
    """A chapter: XML with `size` bytes of text, and `head` in its head if `head` is not empty."""
    top = f"<head><title>A chapter</title>{head}</head>".encode() if head else b""
    return (b'<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml">' + top
            + b'<body>\n<p class="a">'
            + text(size, seed).replace(b"\n", b"</p>\n<p>") + b" &amp; so on.</p>\n</body></html>\n")


# The book's only style sheet, which every chapter links. It imports a sheet that the book does not have.
SHEET = (b'@import "fonts/faces.css";\np { text-indent: 1em; margin: 0 }\np.a { text-indent: 0 }\n'
         b"h1, h2 { font-weight: bold }\n")


def head_of_chapter(chapter: int) -> str:
    """What a chapter's head asks for: the book's sheet; a sheet for print, if the chapter's number is odd; a sheet
    that the book does not have, if it is the second chapter; and rules of its own, if it is the first."""
    head = '<link rel="stylesheet" type="text/css" href="book.css"/>'
    if chapter % 2 == 1:
        head += '<link rel="stylesheet" href="print.css" media="print"/>'
    if chapter == 1:
        head += '<link rel="stylesheet" href="styles/gone.css"/>'
    if chapter == 0:
        head += "<style>p.a { text-indent: 2em }</style>"
    return head


def sheets_expected(chapters: int) -> dict:
    """The sheets that the documents of a book with `chapters` chapters are given, computed from what make_book()
    puts in them: the lines that the checksum covers (epub/sheets_digest.h), and the counts."""
    lines = b""
    left_out = {"link for another medium": 0, "link to a file not in the book": 0,
                "import of a file not in the book": 0}
    for chapter in range(chapters):
        lines += b"D OEBPS/chapter%02d.xhtml\nS OEBPS/book.css\n" % chapter
        if chapter == 0:
            lines += b"S <style>\n"
        # What was left out for the chapter, in the order of the kinds.
        if chapter % 2 == 1:
            lines += b"X link for another medium 1\n"
            left_out["link for another medium"] += 1
        if chapter == 1:
            lines += b"X link to a file not in the book 1\n"
            left_out["link to a file not in the book"] += 1
        lines += b"X import of a file not in the book 1\n"
        left_out["import of a file not in the book"] += 1
    # The spine's last document, which has no head.
    lines += b"D OEBPS/kept-as-it-is.xhtml\n"
    return {"documents": chapters + 1, "given": chapters + 1, "read": 1, "own": 1, "checksum": zlib.crc32(lines),
            "left_out": {kind: count for kind, count in left_out.items() if count}}


def make_book(path: Path, seed: int, chapters: int) -> None:
    """An EPUB whose package lists what is in it, and whose XML files are all valid XML but one.

    It has an NCX, and, if `seed` is a multiple of 200, a nav as well, which
    lists less than the NCX does.
    """
    manifest = "".join(f'<item id="c{chapter}" href="chapter{chapter:02d}.xhtml" media-type="application/xhtml+xml"/>'
                       for chapter in range(chapters))
    manifest += ('<item id="kept" href="kept-as-it-is.xhtml" media-type="application/xhtml+xml"/>'
                 '<item id="odd" href="not-xml.xhtml" media-type="application/xhtml+xml"/>'
                 '<item id="cover" href="images/cover.jpg" media-type="image/jpeg" properties="cover-image"/>'
                 '<item id="css" href="book.css" media-type="text/css"/>'
                 '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>')
    with_nav = seed % 200 == 0
    if with_nav:
        manifest += '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>'
    points = "".join(f'<navPoint><navLabel><text>Chapter {chapter}:\n  Night &amp; Day</text></navLabel>'
                     f'<content src="chapter{chapter:02d}.xhtml{"#s" + str(chapter) if chapter % 2 else ""}"/></navPoint>\n'
                     for chapter in range(chapters))
    ncx = ('<?xml version="1.0" encoding="utf-8"?>\n<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>\n'
           f'<navPoint><navLabel><text>Book {seed}</text></navLabel><content src="chapter00.xhtml"/>\n{points}'
           "</navPoint>\n</navMap></ncx>\n")
    links = "".join(f'<li><a href="chapter{chapter:02d}.xhtml">Chapter <i>{chapter}</i></a></li>'
                    for chapter in range(0, chapters, 2))
    nav = ('<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" '
           f'xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><ol>{links}</ol></nav></body></html>\n')
    spine = "".join(f'<itemref idref="c{chapter}"/>' for chapter in range(chapters))
    package = ('<?xml version="1.0" encoding="utf-8"?>\n<package xmlns="http://www.idpf.org/2007/opf" version="3.0">'
               '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
               f"<dc:title>Book {seed} &amp; Its {chapters} Chapters</dc:title><dc:creator>Writer {seed}</dc:creator>"
               f"<dc:language>en</dc:language></metadata>\n<manifest>{manifest}</manifest>\n"
               f'<spine>{spine}<itemref idref="kept" linear="no"/></spine></package>\n')
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
        archive.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="OEBPS/content.opf" '
                         'media-type="application/oebps-package+xml"/></rootfiles></container>', zipfile.ZIP_DEFLATED)
        archive.writestr("OEBPS/content.opf", package, zipfile.ZIP_DEFLATED)
        for chapter in range(chapters):
            archive.writestr(f"OEBPS/chapter{chapter:02d}.xhtml",
                             xhtml(6_000 + 900 * chapter, seed + chapter, head_of_chapter(chapter)),
                             zipfile.ZIP_DEFLATED, compresslevel=1 + chapter % 9)
        archive.writestr("OEBPS/kept-as-it-is.xhtml", xhtml(9_000, seed + 50))
        archive.writestr("OEBPS/not-xml.xhtml", b"<html><body><p>" + text(7_000, seed + 60), zipfile.ZIP_DEFLATED)
        archive.writestr("OEBPS/images/cover.jpg", noise(30_000, seed))
        archive.writestr("OEBPS/book.css", SHEET, zipfile.ZIP_DEFLATED)
        # The tables of contents come last, far from the package and from the first chapter. Reading one leaves a
        # different part of the file in memory than reading the package did, so the next read, of the first
        # chapter's head, costs a read of storage that it would not have cost straight after the package.
        archive.writestr("OEBPS/toc.ncx", ncx, zipfile.ZIP_DEFLATED)
        if with_nav:
            archive.writestr("OEBPS/nav.xhtml", nav, zipfile.ZIP_DEFLATED)


def make_odd_books(books: Path) -> dict[str, dict[str, int]]:
    """Books whose XML ends in ways that make_book()'s does not, and what the check should count in each: the documents,
    those that needed more memory than the parser has, the tokens it shortened, and the entries that did not open."""
    good = xhtml(6_000, 700)
    deep = b"<html><body>" + b"".join(b'<div class="level%d">' % level for level in range(4_000)) + text(50_000, 701)
    long_tag = b'<html><body><p title="' + b"x" * 60_000 + b'">A word.</p>' + text(5_000, 702) + b"</body></html>"
    made = {
        # Too deep for the parser's memory, so it stops, and most of the document is left.
        "deep.epub": ([("good.xhtml", good, zipfile.ZIP_DEFLATED), ("deep.xhtml", deep, zipfile.ZIP_DEFLATED)],
                      {"documents": 2, "refused": 1, "shortened": 0, "not_opened": 0}),
        "long.epub": ([("long.xhtml", long_tag, zipfile.ZIP_DEFLATED), ("good.xhtml", good, zipfile.ZIP_STORED)],
                      {"documents": 2, "refused": 0, "shortened": 1, "not_opened": 0}),
        # Compressed by a method that the ZIP reader does not know.
        "packed.epub": ([("packed.xhtml", good, zipfile.ZIP_BZIP2), ("good.xhtml", good, zipfile.ZIP_DEFLATED)],
                        {"documents": 1, "refused": 0, "shortened": 0, "not_opened": 1}),
    }
    books.mkdir(parents=True)
    for name, (documents, _) in made.items():
        with zipfile.ZipFile(books / name, "w") as archive:
            for document, contents, method in documents:
                archive.writestr(document, contents, method)
    return {name: counts for name, (_, counts) in made.items()}


def run_book_check(app: str, card: Path, capture: Path, milliseconds: int, **settings: object) -> None:
    result = run_application(app, milliseconds, BN_SERIAL_OUT=capture, BN_STORAGE=card, BN_BOOK_CHECK=1,
                             BN_DISPLAY_SPEED=20, **settings)
    expect(result.returncode == 0, f"the desktop application exited with {result.returncode}: {result.stderr!r}")


def blocks_gone_to(size: int) -> int:
    """How many of the sixteen places in a file of `size` bytes lie in a different 4 KB block from the place before."""
    blocks = [((size - 1) * sixteenth // 16) // 4096 for sixteenth in (0, 16, 8, 4, 12, 2, 14, 6, 10, 1, 15, 7, 9, 3, 13, 5)]
    return 1 + sum(1 for before, after in zip(blocks, blocks[1:]) if before != after)


def zip_check(zip_tool: str, path: Path) -> dict[str, int]:
    """What `bn-zip check` reports for a file."""
    result = run(zip_tool, "check", path)
    out = result.stdout.decode()
    totals = re.search(r"(\d+) entries, (\d+) failed; (\d+) bytes read from (\d+) in the file", out)
    reads = re.search(r"sd_reads=(\d+) sd_read_bytes=(\d+)", out)
    expect(totals is not None and reads is not None, f"bn-zip check {path.name} printed {out!r}")
    return {"entries": int(totals[1]), "failed": int(totals[2]), "out": int(totals[3]), "in": int(totals[4]),
            "reads": int(reads[1]), "read_bytes": int(reads[2])}


# The memory that the check gives the parser (BookCheck::kXmlMemoryBytes).
XML_MEMORY_BYTES = 32_768


def xml_check(xml_tool: str, path: Path) -> dict[str, int]:
    """The totals that `bn-xml book` reports for all the XML in a file, with the memory that the check has."""
    result = run(xml_tool, "book", path, "--memory", XML_MEMORY_BYTES)
    out = result.stdout.decode("utf-8", "replace")
    totals = re.search(r"\n(\d+) documents, (\d+) failed; (\d+) events, checksum of all ([0-9a-f]{8}); (\d+) bytes of XML "
                       r"in [\d.]+ ms; most memory used by one: \d+(?:; tokens shortened: (\d+))?(?:; not opened: (\d+))?\n$",
                       out)
    expect(totals is not None, f"bn-xml book {path.name} printed {out[-300:]!r}")
    return {"documents": int(totals[1]), "failed": int(totals[2]), "events": int(totals[3]),
            "checksum": int(totals[4], 16), "bytes": int(totals[5]), "shortened": int(totals[6] or 0),
            "not_opened": int(totals[7] or 0)}


def compare_xml(name: str, book: dict, theirs: dict[str, int], said: str) -> None:
    """Compares the XML that the check found in a book with what bn-xml found there."""
    mine = {"documents": book["xml_documents"], "bytes": book["xml_bytes"], "events": book["xml_events"],
            "checksum": book["xml_checksum"], "shortened": book.get("xml_shortened", 0)}
    for key, value in mine.items():
        expect(value == theirs[key], f"{name}: the book check has the XML's {key} = {value}, bn-xml has {theirs[key]}:\n{said}")


def epub_info(epub_tool: str, path: Path) -> dict:
    """What `bn-epub info` reports of a book's package, and what reading the package cost."""
    result = run(epub_tool, "info", path)
    out = result.stdout.decode("utf-8", "replace")
    expect(result.returncode == 0, f"bn-epub info {path.name} exited with {result.returncode}: {result.stderr!r}")
    said = dict(line.split(": ", 1) for line in out.splitlines() if ": " in line)
    reads = re.search(r"sd_reads=(\d+) sd_read_bytes=(\d+)", said.get("cost", ""))
    expect(reads is not None and "checksum" in said, f"bn-epub info {path.name} printed {out[-400:]!r}")
    return {"title": said["title"], "author": said["author"], "language": said["language"],
            "files": int(said["manifest"]), "documents": int(said["spine"]), "cover": said["cover"].split()[0],
            "nav": said["nav"] != "-", "ncx": said["ncx"] != "-", "checksum": int(said["checksum"], 16),
            "memory": int(said["memory"]), "reads": int(reads[1]), "read_bytes": int(reads[2])}


def epub_toc(epub_tool: str, path: Path) -> dict:
    """What `bn-epub toc` reports of a book's table of contents, and what reading the package and then the
    table cost."""
    result = run(epub_tool, "toc", path)
    out = result.stdout.decode("utf-8", "replace")
    expect(result.returncode == 0, f"bn-epub toc {path.name} exited with {result.returncode}: {result.stderr!r}")
    said = dict(line.split(": ", 1) for line in out.splitlines() if ": " in line and "\t" not in line)
    reads = re.search(r"sd_reads=(\d+) sd_read_bytes=(\d+)", said.get("cost", ""))
    expect(reads is not None and "checksum" in said, f"bn-epub toc {path.name} printed {out[-400:]!r}")
    depths = [int(line.split("\t")[0]) for line in out.splitlines() if "\t" in line]
    return {"kind": said["toc"], "entries": int(said["entries"]), "levels": max(depths, default=-1) + 1,
            "checksum": int(said["checksum"], 16), "reads": int(reads[1]), "read_bytes": int(reads[2])}


def css_sheets(css_tool: str, path: Path) -> dict:
    """The sheets that `bn-css sheets --spine` reports the documents of a book's spine are given, and what finding
    them cost."""
    result = run(css_tool, "sheets", path, "--spine")
    out = result.stdout.decode("utf-8", "replace")
    expect(result.returncode == 0,
           f"bn-css sheets --spine {path.name} exited with {result.returncode}: {result.stderr!r}")
    said = dict(re.findall(r"\b((?:sheets|css_table)_\w+)=(\w+)", out))
    kinds = re.search(r"^left_out(.*)$", out, re.MULTILINE)
    expect("sheets_checksum" in said and "css_table_bytes" in said and kinds is not None,
           f"bn-css sheets --spine {path.name} printed {out[-500:]!r}")
    left_out = {kind.replace("_", " "): int(count) for kind, count in re.findall(r"(\w+)=(\d+)", kinds[1])}
    return {"documents": int(said["sheets_documents"]), "given": int(said["sheets_given"]),
            "read": int(said["sheets_read"]), "own": int(said["sheets_own"]),
            "checksum": int(said["sheets_checksum"], 16), "table": int(said["css_table_bytes"]),
            "rules": int(said["css_table_rules"]), "names": int(said["sheets_names_bytes"]),
            "reads": int(said["sheets_reads"]), "read_bytes": int(said["sheets_read_bytes"]), "left_out": left_out,
            "unopened": int(said["sheets_unopened"]), "absent": int(said["sheets_absent"])}


def reported(lines: list[str]) -> dict[str, dict]:
    """What the book check logged about each book, keyed by the book's path."""
    books: dict[int, dict] = {}
    for line in lines:
        match = re.match(r"book (\d+): (.*)$", line)
        if not match:
            continue
        number, rest = int(match[1]), match[2]
        book = books.setdefault(number, {})
        if begun := re.match(r"(\d+) bytes, (/.*)$", rest):
            book.update(size=int(begun[1]), path=begun[2])
        elif ended := re.match(r"(ok|FAILED)\. (?:(\d+) of )?(\d+) entr(?:y|ies), (\d+) bytes read from (\d+) "
                               r"in the file\. Finding the directory took (\d+) reads?, \d+ ms\."
                               r"(?: First to fail: entry (\d+), (.*))?$", rest):
            book.update(ok=ended[1] == "ok", failed=int(ended[2] or 0), entries=int(ended[3]), out=int(ended[4]),
                        **{"in": int(ended[5])}, open_reads=int(ended[6]),
                        first_failed=int(ended[7] or 0), failure=ended[8] or "")
        elif times := re.match(r"card \d+ ms for (\d+) reads? of (\d+) bytes \(\d+ KB/s\); inflating \d+ ms: "
                               r"(\d+) bytes in \(\d+ KB/s\), (\d+) out \(\d+ KB/s\); total \d+ ms\.$", rest):
            book.update(reads=int(times[1]), read_bytes=int(times[2]), inflated_in=int(times[3]),
                        inflated_out=int(times[4]))
        elif xml := re.match(r"XML: (\d+) documents?, (\d+) bytes, (\d+) events?, checksum ([0-9a-f]{8}); "
                             r"parsing \d+ ms \(\d+ KB/s\); most memory (\d+)\."
                             r"(?: Not XML: (\d+)\.)?(?: Out of memory: (\d+)\.)?$", rest):
            book.update(xml_documents=int(xml[1]), xml_bytes=int(xml[2]), xml_events=int(xml[3]),
                        xml_checksum=int(xml[4], 16), xml_memory=int(xml[5]), xml_not=int(xml[6] or 0),
                        xml_refused=int(xml[7] or 0))
        elif shortened := re.match(r"XML: (\d+) tokens? shortened to the \d+ bytes that the parser's memory has room for\.$",
                                   rest):
            book.update(xml_shortened=int(shortened[1]))
        elif opened := re.match(r"opened (\d+) times? in (\d+) us, the longest (\d+) us; position (\d+) in the "
                                r"listing of its folder\.$", rest):
            book.update(opens=int(opened[1]), open_us=int(opened[2]), open_longest=int(opened[3]),
                        listed_at=int(opened[4]))
        elif went := re.match(r"places: 16 far apart, (\d+) reads? in (\d+) us, the slowest place (\d+) us\.$", rest):
            book.update(place_reads=int(went[1]), place_us=int(went[2]), place_longest=int(went[3]))
        elif rest == "ok. Not read through.":
            book.update(ok=True, not_read_through=True)
        elif unread := re.match(r"FAILED\. The check cannot read it: (.*)$", rest):
            book.update(ok=False, unreadable=unread[1])
        elif names := re.match(r"package: (title \".*\"|no title), (author \".*\"|no author), "
                               r"(language \".*\"|no language)\.$", rest):
            book.update(package_names=names[0])
        elif package := re.match(r"package: (\d+) files?, (\d+) documents?, (?:cover (\w+)|no cover), (no nav|nav), "
                                 r"(no ncx|ncx); memory (\d+); checksum ([0-9a-f]{8})\.(.*)$", rest):
            book.update(package_files=int(package[1]), package_documents=int(package[2]), package_cover=package[3] or "-",
                        package_nav=package[4] == "nav", package_ncx=package[5] == "ncx",
                        package_memory=int(package[6]), package_checksum=int(package[7], 16), package_amiss=package[8])
        elif cost := re.match(r"package: \d+ ms: card \d+ ms for (\d+) reads? of (\d+) bytes\.$", rest):
            book.update(package_reads=int(cost[1]), package_read_bytes=int(cost[2]))
        elif unread := re.match(r"package: NOT READ: (.*)\. \d+ ms: card \d+ ms for \d+ reads? of \d+ bytes\.$", rest):
            book.update(package_not_read=unread[1])
        elif toc := re.match(r"contents: (nav|ncx), (\d+) entr(?:y|ies), (\d+) levels?; checksum ([0-9a-f]{8}); "
                             r"\d+ ms: card \d+ ms for (\d+) reads? of (\d+) bytes\.(.*)$", rest):
            book.update(toc_kind=toc[1], toc_entries=int(toc[2]), toc_levels=int(toc[3]), toc_checksum=int(toc[4], 16),
                        toc_reads=int(toc[5]), toc_read_bytes=int(toc[6]), toc_amiss=toc[7])
        elif re.match(r"contents: (none\.|NOT READ: .*)$", rest):
            book.update(toc_missing=rest)
        elif styles := re.match(r"styles: (\d+) documents?, (\d+) sheets? given, (\d+) read, (\d+) with rules of "
                                r"(?:its|their) own; checksum ([0-9a-f]{8})\.(.*)$", rest):
            book.update(styles_documents=int(styles[1]), styles_given=int(styles[2]), styles_read=int(styles[3]),
                        styles_own=int(styles[4]), styles_checksum=int(styles[5], 16), styles_amiss=styles[6])
        elif table := re.match(r"styles: table (\d+) bytes, (\d+) rules?, names (\d+) bytes; \d+ ms: card \d+ ms "
                               r"for (\d+) reads? of (\d+) bytes\.$", rest):
            book.update(styles_table=int(table[1]), styles_rules=int(table[2]), styles_names=int(table[3]),
                        styles_reads=int(table[4]), styles_read_bytes=int(table[5]))
        elif left := re.match(r"styles: left out (\d+): (.*)\.$", rest):
            book.setdefault("styles_left_out", {})[left[2]] = int(left[1])
        else:
            raise Failure(f"the book check logged a line about book {number} that the test cannot parse: {line!r}")
    return {book["path"]: book for book in books.values()}


def main() -> int:
    if len(sys.argv) != 8:
        print(__doc__, file=sys.stderr)
        return 2
    app, trace_tool, zip_tool, xml_tool, epub_tool, css_tool = (str(Path(argument).resolve())
                                                                for argument in sys.argv[1:7])
    work = Path(sys.argv[7]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    card = work / "card"
    books = card / "books"
    (books / "more").mkdir(parents=True)

    try:
        # Two sound books, one of them with a name that a shell would need quoted.
        make_book(books / "first.epub", 1, 4)
        make_book(books / "Second Book, the (2nd ed.).EPUB", 100, 12)
        # A book with one byte changed in the middle of its seventh entry's data.
        make_book(books / "damaged.epub", 200, 8)
        with zipfile.ZipFile(books / "damaged.epub") as archive:
            info = archive.infolist()[6]
        damaged = bytearray((books / "damaged.epub").read_bytes())
        damaged[info.header_offset + 30 + len(info.filename) + info.compress_size // 2] ^= 0x55
        (books / "damaged.epub").write_bytes(damaged)
        # A file that has a book's name but is not a book.
        (books / "not-a-book.epub").write_bytes(text(5_000, 300))
        # A book in a folder, which the check looks in.
        make_book(books / "more" / "In a Folder.epub", 400, 2)
        # And what the check must not read at all: other files, the files
        # that some computers leave beside the real ones, a folder with a
        # book's name, a book two folders down, and one outside /books.
        (books / "notes.txt").write_bytes(b"not a book")
        (books / "._first.epub").write_bytes(b"left by a computer")
        (books / "folder.epub").mkdir()
        (books / "more" / "deeper").mkdir()
        make_book(books / "more" / "deeper" / "too-deep.epub", 450, 2)
        make_book(card / "top.epub", 500, 2)

        # The application works on the check a little each turn, and how
        # long a turn takes depends on the computer. So the test gives it
        # longer if it has not finished.
        capture = work / "capture.bin"
        lines: list[str] = []
        for milliseconds in (1_500, 6_000, 30_000):
            run_book_check(app, card, capture, milliseconds)
            lines = log_lines(trace_tool, capture)
            if any(line.startswith("book check: card ") for line in lines):
                break
        said = "\n".join(lines)
        expect(any(line.startswith("book check: card ") for line in lines),
               f"the book check did not finish in 30 seconds. It logged:\n{said}")
        expect(any(re.match(r"book check: checksumming 262144 bytes in memory took \d+ us \(\d+ KB/s\)\.$", line)
                   for line in lines), f"the book check logged no line about the checksum:\n{said}")

        found = reported(lines)
        names = {"/books/first.epub", "/books/Second Book, the (2nd ed.).EPUB", "/books/damaged.epub",
                 "/books/not-a-book.epub", "/books/more/In a Folder.epub"}
        expect(set(found) == names, f"the book check read the books {sorted(found)}:\n{said}")

        total = {"entries": 0, "failed": 0, "out": 0, "in": 0, "reads": 0, "read_bytes": 0}
        xml_total = {"documents": 0, "events": 0, "not": 0}
        package_total = {"reads": 0, "read_bytes": 0, "memory": 0}
        toc_total = {"read": 0, "nav": 0, "entries": 0, "reads": 0, "read_bytes": 0}
        styles_total = {"documents": 0, "given": 0, "read": 0, "own": 0, "reads": 0, "read_bytes": 0, "table": 0,
                        "names": 0}
        styles_left_out: dict[str, int] = {}
        for name in sorted(names - {"/books/not-a-book.epub"}):
            path = card / name[1:]
            book = found[name]
            expect(book["size"] == path.stat().st_size, f"{name}: the book check reports size {book['size']}")
            # Against bn-zip, which reads the file the same way.
            theirs = zip_check(zip_tool, path)
            for key in ("entries", "failed", "out", "in", "reads", "read_bytes"):
                expect(book[key] == theirs[key],
                       f"{name}: the book check has {key} = {book[key]}, bn-zip check has {theirs[key]}:\n{said}")
                total[key] += book[key]
            # Against zipfile, which shares nothing with either.
            with zipfile.ZipFile(path) as archive:
                infos = archive.infolist()
            expect(book["entries"] == len(infos),
                   f"{name}: the book check reports {book['entries']} entries, Python's zipfile {len(infos)}")
            expect(book["in"] == sum(info.compress_size for info in infos),
                   f"{name}: the bytes in the file differ from zipfile's compressed sizes")
            deflated = [info for info in infos if info.compress_type == zipfile.ZIP_DEFLATED]
            expect(book["inflated_in"] == sum(info.compress_size for info in deflated),
                   f"{name}: the inflater's input differs from zipfile's compressed sizes")
            # Its XML against bn-xml, which parses the same documents. The
            # book has one file that is not XML, and both stop in it at
            # the same place.
            theirs_xml = xml_check(xml_tool, path)
            # (Everything in the book but its mimetype, its cover and its style sheet.)
            expect(book["xml_documents"] == theirs_xml["documents"] == len(infos) - 3,
                   f"{name}: {book['xml_documents']} XML documents, bn-xml has {theirs_xml['documents']}:\n{said}")
            expect(book["xml_refused"] == 0 and book["xml_memory"] > 2_000,
                   f"{name}: the parser ran out of memory, or used 2000 bytes or less:\n{said}")
            xml_total["documents"] += book["xml_documents"]
            xml_total["events"] += book["xml_events"]
            xml_total["not"] += book["xml_not"]
            compare_xml(name, book, theirs_xml, said)
            if name != "/books/damaged.epub":
                expect(book["xml_not"] == theirs_xml["failed"] == 1,
                       f"{name}: the book check and bn-xml should each find one file that is not XML:\n{said}")
            # Its package against bn-epub, which opens the book and reads
            # it the same way. (The damaged book's package is whole.)
            theirs_package = epub_info(epub_tool, path)
            expect("package_not_read" not in book and "package_checksum" in book and "package_reads" in book,
                   f"{name}: its package should have been read:\n{said}")
            mine = {"files": book["package_files"], "documents": book["package_documents"],
                    "cover": book["package_cover"], "nav": book["package_nav"], "ncx": book["package_ncx"],
                    "checksum": book["package_checksum"], "memory": book["package_memory"],
                    "reads": book["package_reads"], "read_bytes": book["package_read_bytes"]}
            for key, value in mine.items():
                expect(value == theirs_package[key],
                       f"{name}: the book check has the package's {key} = {value!r}, bn-epub has "
                       f"{theirs_package[key]!r}:\n{said}")
            expect(book["package_names"] == f'package: title "{theirs_package["title"]}", author '
                   f'"{theirs_package["author"]}", language "{theirs_package["language"]}".',
                   f"{name}: the book check has {book['package_names']!r}, bn-epub has {theirs_package!r}")
            tables = sum(1 for info in infos if info.filename in ("OEBPS/toc.ncx", "OEBPS/nav.xhtml"))
            expect(book["package_amiss"] == "" and theirs_package["documents"] == len(infos) - 6 - tables
                   and theirs_package["files"] == len(infos) - 3 and theirs_package["cover"] == "jpeg",
                   f"{name}: the package should list every file but itself, the container and the mimetype:\n{said}")
            # Its table of contents against bn-epub, which reads the
            # package and then the table with the book still open, as the
            # check does, so the reads of the two together equal bn-epub's.
            theirs_toc = epub_toc(epub_tool, path)
            expect("toc_missing" not in book and "toc_checksum" in book,
                   f"{name}: its table of contents should have been read:\n{said}")
            mine_toc = {"kind": book["toc_kind"], "entries": book["toc_entries"], "levels": book["toc_levels"],
                        "checksum": book["toc_checksum"], "reads": book["package_reads"] + book["toc_reads"],
                        "read_bytes": book["package_read_bytes"] + book["toc_read_bytes"]}
            for key, value in mine_toc.items():
                expect(value == theirs_toc[key],
                       f"{name}: the book check has the table of contents' {key} = {value!r}, bn-epub has "
                       f"{theirs_toc[key]!r}:\n{said}")
            chapters = len(infos) - 7 - tables  # The spine has one more document, which is not a chapter.
            expect(book["toc_amiss"] == "" and
                   (book["toc_kind"], book["toc_entries"], book["toc_levels"]) ==
                   (("nav", (chapters + 1) // 2, 1) if tables == 2 else ("ncx", chapters + 1, 2)),
                   f"{name}: {chapters} chapters, and its table of contents has {book['toc_entries']} entries "
                   f"in {book['toc_levels']} levels as {book['toc_kind']}:\n{said}")
            # The sheets that its documents request, against bn-css, which opens the book, reads its package and its
            # table of contents, and then finds the sheets the same way, read for read; and against what this test
            # put in each chapter's head. (The damaged book's heads are intact: the damage is further in.)
            theirs_styles = css_sheets(css_tool, path)
            expect("styles_checksum" in book and "styles_table" in book,
                   f"{name}: the book check should have found the sheets of its documents:\n{said}")
            mine_styles = {"documents": book["styles_documents"], "given": book["styles_given"],
                           "read": book["styles_read"], "own": book["styles_own"], "checksum": book["styles_checksum"],
                           "table": book["styles_table"], "rules": book["styles_rules"], "names": book["styles_names"],
                           "reads": book["styles_reads"], "read_bytes": book["styles_read_bytes"],
                           "left_out": book.get("styles_left_out", {})}
            for key, value in mine_styles.items():
                expect(value == theirs_styles[key],
                       f"{name}: the book check has the styles' {key} = {value!r}, bn-css has "
                       f"{theirs_styles[key]!r}:\n{said}")
            expect(book["styles_amiss"] == "" and theirs_styles["unopened"] == 0 and theirs_styles["absent"] == 0,
                   f"{name}: every document of its spine should open:\n{said}")
            put_there = sheets_expected(chapters)
            for key, value in put_there.items():
                expect(mine_styles[key] == value,
                       f"{name}: the book check has the styles' {key} = {mine_styles[key]!r}, and what the test wrote in "
                       f"its {chapters} chapters totals {value!r}:\n{said}")
            # Its only sheet: three rules, and the names of that sheet and of the two sheets that are missing.
            expect(book["styles_rules"] == 3 and book["styles_table"] > 100 and book["styles_names"] > 30,
                   f"{name}: the style table should have 3 rules, over 100 bytes, and names over 30 bytes:\n{said}")
            for key in ("documents", "given", "read", "own", "reads", "read_bytes"):
                styles_total[key] += mine_styles[key]
            for key in ("table", "names"):
                styles_total[key] = max(styles_total[key], mine_styles[key])
            for kind, count in mine_styles["left_out"].items():
                styles_left_out[kind] = styles_left_out.get(kind, 0) + count
            toc_total["read"] += 1
            toc_total["nav"] += book["toc_kind"] == "nav"
            toc_total["entries"] += book["toc_entries"]
            toc_total["reads"] += book["toc_reads"]
            toc_total["read_bytes"] += book["toc_read_bytes"]
            package_total["reads"] += book["package_reads"]
            package_total["read_bytes"] += book["package_read_bytes"]
            package_total["memory"] = max(package_total["memory"], book["package_memory"])
            if name != "/books/damaged.epub":
                expect(book["ok"] and book["failed"] == 0, f"{name} should have passed:\n{said}")
                expect(book["out"] == sum(info.file_size for info in infos),
                       f"{name}: the bytes read out differ from zipfile's sizes")
                expect(book["inflated_out"] == sum(info.file_size for info in deflated),
                       f"{name}: the inflater's output differs from zipfile's sizes")
        hurt = found["/books/damaged.epub"]
        expect(not hurt["ok"] and hurt["failed"] == 1 and hurt["first_failed"] == 7,
               f"the damaged book should fail at its seventh entry and nowhere else:\n{said}")
        expect(hurt["failure"] in ("bad checksum", "damaged"), f"the damaged entry failed as {hurt['failure']!r}")
        expect(found["/books/not-a-book.epub"].get("unreadable") == "not a zip file",
               f"the book check should report the file that is not a book as not a zip file:\n{said}")
        expect(not any(key.startswith("package") for key in found["/books/not-a-book.epub"]),
               f"the book check should report no package for the file that is not a book:\n{said}")

        # All of them together.
        last = (f"book check: FAILED. 2 of 5 books, 1 of {total['entries']} entries, "
                f"{total['out']} bytes read from {total['in']} in the files.")
        expect(last in lines, f"the last line should be {last!r}:\n{said}")
        expect(any(line.startswith(f"book check: card ") and
                   f" ms for {total['reads']} reads of {total['read_bytes']} bytes " in line for line in lines),
               f"the reads of all the books together should be {total['reads']}:\n{said}")
        expect(any(line.startswith(f"book check: XML: {xml_total['documents']} documents, ") and
                   f" bytes, {xml_total['events']} events; parsing " in line and
                   line.endswith(f" bytes of events checksummed. Not XML: {xml_total['not']}.") for line in lines),
               f"the XML of all the books together should be {xml_total}:\n{said}")
        expect(any(re.match(r"book check: XML memory: the most a document used \d+ bytes; documents over 8 KB: \d+, "
                            r"over 12 KB: 0, over 16 KB: 0\.$", line) for line in lines),
               f"the line about the parser's memory is missing or wrong:\n{said}")
        expect(any(line.startswith("book check: packages: 4 read; ") and
                   f" ms for {package_total['reads']} reads of {package_total['read_bytes']} bytes; the slowest book "
                   in line and line.endswith(f" ms; the most memory for one book {package_total['memory']}.")
                   for line in lines),
               f"the packages of all the books together should be {package_total}:\n{said}")
        expect(any(line.startswith(f"book check: contents: 4 read ({toc_total['nav']} nav), {toc_total['entries']} "
                                   "entries; ") and
                   f" ms for {toc_total['reads']} reads of {toc_total['read_bytes']} bytes; the slowest book " in line
                   for line in lines) and toc_total["nav"] == 2,
               f"the tables of contents of all the books together should be {toc_total}:\n{said}")
        expect(f"book check: styles: {styles_total['documents']} documents of 4 books, {styles_total['given']} "
               f"sheets given, {styles_total['read']} read, {styles_total['own']} with rules of their own." in lines,
               f"the styles of all the books together should be {styles_total}:\n{said}")
        expect(any(line.startswith("book check: styles: ") and
                   f" ms for {styles_total['reads']} reads of {styles_total['read_bytes']} bytes; the slowest book "
                   in line and line.endswith(f" ms; the most memory for one book: table {styles_total['table']} bytes, "
                                             f"names {styles_total['names']} bytes.") for line in lines),
               f"the cost of finding the styles of all the books should be {styles_total}:\n{said}")
        for kind, count in styles_left_out.items():
            expect(f"book check: styles: left out {count}: {kind}." in lines,
                   f"the book check should log {count} of {kind!r} left out across all the books:\n{said}")
        expect(len(styles_left_out) == 3, f"expected three kinds of thing left out: {styles_left_out}")
        # The check opened each book four times, twice for its package and twice to read it through, and so it did
        # the file that is not a book, which it could not read either time. It logs a line about that for each book
        # that it could read; and no two books in one folder have the same position in its listing.
        opened = [book for book in found.values() if "opens" in book]
        expect(len(opened) == 4 and all(book["opens"] == 4 and book["open_us"] >= book["open_longest"] > 0
                                        for book in opened),
               f"the book check should open each of 4 books four times, with consistent times:\n{said}")
        places = [(book["path"].rpartition("/")[0], book["listed_at"]) for book in opened]
        expect(len(set(places)) == 4 and all(place >= 1 for _, place in places) and
               found["/books/more/In a Folder.epub"]["listed_at"] <= 3,
               f"the books' positions in their folders' listings are wrong:\n{said}")
        expect(any(re.match(r"book check: files opened 20 times in \d+ ms; the longest \d+ us\.$", line)
                   for line in lines), f"the book check logged no line about opening files:\n{said}")
        # The check went to sixteen places in each book: one storage read for every place that is not in the block
        # of the place before, except perhaps for the first, whose block the file may already hold.
        for book in opened:
            most = blocks_gone_to(book["size"])
            expect(most - 1 <= book["place_reads"] <= most and book["place_us"] >= book["place_longest"],
                   f"{book['path']}: seeking to sixteen places should take {most} reads or one fewer:\n{said}")
        place_reads = sum(book["place_reads"] for book in opened)
        expect(any(re.match(rf"book check: places: {place_reads} reads in \d+ ms; the slowest place \d+ us\.$", line)
                   for line in lines),
               f"the book check logged no line about seeking to places with {place_reads} reads:\n{said}")
        expect("top.epub" not in said and "too-deep" not in said,
               f"the book check should read only /books and the folders in it:\n{said}")
        expect("book check: skipped 1 folder inside a folder: the check looks only one level down." in lines,
               f"the book check should log the skipped folder two levels down:\n{said}")

        # A brief check opens the same books and reads none through: it reports the same packages and tables of
        # contents, opens each file twice rather than four times, and does not find the damage inside an entry.
        brief_lines: list[str] = []
        for milliseconds in (1_500, 6_000, 30_000):
            run_book_check(app, card, capture, milliseconds, BN_BOOK_CHECK_BRIEF=1)
            brief_lines = log_lines(trace_tool, capture)
            if any(line.startswith("book check: the longest step: ") for line in brief_lines):
                break
        brief_said = "\n".join(brief_lines)
        expect("book check: FAILED. 1 of 5 books opened, none read through." in brief_lines,
               f"the brief check's summary line is missing:\n{brief_said}")
        briefly = reported(brief_lines)
        expect(set(briefly) == names, f"the brief check opened the books {sorted(briefly)}:\n{brief_said}")
        for name in sorted(names - {"/books/not-a-book.epub"}):
            book, whole = briefly[name], found[name]
            expect(book.get("not_read_through") is True and "entries" not in book and "xml_documents" not in book,
                   f"{name}: a brief check should not read it through:\n{brief_said}")
            expect(not any(key.startswith("styles") for key in book),
                   f"{name}: a brief check should find no sheets:\n{brief_said}")
            expect(book["opens"] == 2, f"{name}: a brief check should open the file twice:\n{brief_said}")
            for figure in ("package_checksum", "package_reads", "toc_checksum", "toc_reads", "toc_entries",
                           "place_reads"):
                expect(book[figure] == whole[figure],
                       f"{name}: {figure} is {book[figure]} in a brief check and {whole[figure]} in a whole one")
        expect("unreadable" in briefly["/books/not-a-book.epub"],
               f"the brief check should report the file that is not a book as unreadable:\n{brief_said}")
        expect(not any(line.startswith(("book check: card ", "book check: XML")) for line in brief_lines),
               f"a brief check should log nothing about reading or XML:\n{brief_said}")

        # With no /books, the check looks in the top directory.
        shutil.rmtree(books)
        for milliseconds in (1_500, 6_000, 30_000):
            run_book_check(app, card, capture, milliseconds)
            lines = log_lines(trace_tool, capture)
            if any(line.startswith("book check: card ") for line in lines):
                break
        said = "\n".join(lines)
        expect("book check: there is no /books. Looking in the top directory." in lines,
               f"the book check should log that there is no /books:\n{said}")
        expect(list(reported(lines)) == ["/top.epub"],
               f"the book check should read only the book in the top directory:\n{said}")
        expect(any(line.startswith("book check: passed. 1 book, ") for line in lines),
               f"the book check should pass:\n{said}")

        # Books whose XML the parser does not read to its end, or not at all, or not whole.
        odd = work / "odd"
        expected_odd = make_odd_books(odd / "books")
        for milliseconds in (1_500, 6_000, 30_000):
            run_book_check(app, odd, capture, milliseconds)
            lines = log_lines(trace_tool, capture)
            if any(line.startswith("book check: card ") for line in lines):
                break
        said = "\n".join(lines)
        found = reported(lines)
        for name, counts in expected_odd.items():
            book = found["/books/" + name]
            theirs_xml = xml_check(xml_tool, odd / "books" / name)
            compare_xml(name, book, theirs_xml, said)
            mine = {"documents": book["xml_documents"], "refused": book["xml_refused"],
                    "shortened": book.get("xml_shortened", 0), "not_opened": book["failed"]}
            expect(mine == counts and theirs_xml["not_opened"] == counts["not_opened"],
                   f"{name}: the book check counted {mine}, bn-xml {theirs_xml}, and the test wrote {counts}:\n{said}")
        expect(any(re.match(r"book check: XML: 1 token shortened to the \d+ bytes that the parser's memory has room for\.$", line)
                   for line in lines), f"the check should log the shortened tokens of all the books:\n{said}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"the book check agrees with bn-zip, bn-xml, bn-epub and zipfile about 4 books: {total['entries']} entries, "
          f"{total['reads']} reads, {xml_total['documents']} XML documents, {xml_total['events']} events, "
          f"4 packages in {package_total['reads']} reads, 4 tables of contents with {toc_total['entries']} entries")
    return 0


if __name__ == "__main__":
    sys.exit(main())
