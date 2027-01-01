#!/usr/bin/env python3
"""Tests bn-epub, and with it the package reader and the reader of the tables of
contents. CTest runs it.

This script writes books with Python's zipfile module. It compares the tool's
output for each book, line by line, with what reference/package.py finds with
Python's own XML parser: the title, the author, the language, the cover, the
spine, and every entry of the tables of contents.

usage: epub_tool.py BN_EPUB WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Keeps Python from writing compiled copies of the tests' modules.

from reference.package import package_lines, toc_lines  # noqa: E402
from support import Failure, environment_with, expect, run  # noqa: E402


def container(package_path: str) -> str:
    return ('<?xml version="1.0"?>\n<container version="1.0" '
            'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
            f'<rootfile full-path="{package_path}" media-type="application/oebps-package+xml"/>'
            "</rootfiles></container>\n")


def write_book(path: Path, package_path: str, package: str, files: dict[str, bytes], order: random.Random | None,
               container_name: str = "META-INF/container.xml", package_name: str | None = None) -> None:
    """Writes a book as a ZIP file, with its files in the given order, or
    shuffled by `order`.

    `container_name` and `package_name` are the names of the container and the
    package in the ZIP file. Without `package_name`, the package has the path
    that the container states.
    """
    entries = [(container_name, container(package_path).encode()), (package_name or package_path, package.encode())]
    entries += list(files.items())
    if order is not None:
        order.shuffle(entries)
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
        for name, data in entries:
            archive.writestr(name, data, zipfile.ZIP_DEFLATED if len(name) % 3 else zipfile.ZIP_STORED)


def unmark_names(path: Path) -> None:
    """Clears the flag that marks a name as UTF-8 in every header of the ZIP
    file.
    """
    data = bytearray(path.read_bytes())
    with zipfile.ZipFile(path) as archive:
        at = archive.start_dir
        for info in archive.infolist():
            data[info.header_offset + 7] &= 0xF7  # Bit 11 of the flags, in the entry's local header.
            assert data[at:at + 4] == b"PK\x01\x02"
            data[at + 9] &= 0xF7  # The same bit, in the entry's record in the directory.
            at += 46 + int.from_bytes(data[at + 28:at + 30], "little") + int.from_bytes(data[at + 30:at + 32], "little") \
                + int.from_bytes(data[at + 32:at + 34], "little")
    path.write_bytes(data)


def tables(names: list[str], with_nav: bool) -> dict[str, bytes]:
    """Returns the tables of contents of a book with these chapters, in parts of
    ten chapters: an NCX, and a nav if `with_nav`.

    The two tables differ. A part of the NCX links to its first chapter, and a
    part of the nav is a heading without a link. The entry for every third
    chapter links to a position within the chapter.
    """
    def target(number: int) -> str:
        return names[number].replace(" ", "%20") + (f"#s{number}" if number % 3 == 0 else "")

    points = []
    items = []
    for first in range(0, len(names), 10):
        part = range(first, min(first + 10, len(names)))
        inner = "".join(f'<navPoint id="c{n}" playOrder="{n + 2}"><navLabel><text>Chapter&#160;{n}:\n      The  Tale &amp; '
                        f'Its Telling</text></navLabel><content src="{target(n)}"/></navPoint>\n' for n in part)
        points.append(f'<navPoint id="p{first}"><navLabel><text>Part {first // 10 + 1}</text></navLabel>'
                      f'<content src="{target(first).split("#")[0]}"/>\n{inner}</navPoint>\n')
        links = "".join(f'<li><a href="{target(n)}">Chapter <i>{n}</i>:<br/> The <b>Tale</b></a></li>\n' for n in part)
        items.append(f"<li><span>Part {first // 10 + 1}</span>\n<ol>\n{links}</ol></li>\n")
    ncx = ('<?xml version="1.0" encoding="UTF-8"?>\n<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">\n'
           "<head/><docTitle><text>A Novel</text></docTitle>\n<navMap>\n" + "".join(points) + "</navMap>\n"
           '<pageList><pageTarget type="normal" value="1"><navLabel><text>1</text></navLabel>'
           f'<content src="{target(0)}"/></pageTarget></pageList>\n</ncx>\n')
    made = {"OEBPS/toc.ncx": ncx.encode()}
    if with_nav:
        nav = ('<?xml version="1.0" encoding="UTF-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" '
               'xmlns:epub="http://www.idpf.org/2007/ops">\n<head><title>Contents</title></head>\n<body>\n'
               f'<nav epub:type="landmarks"><ol><li><a epub:type="bodymatter" href="{target(0)}">Start</a></li></ol></nav>\n'
               '<nav epub:type="toc" id="toc"><h1>Contents</h1>\n<ol>\n' + "".join(items) + "</ol>\n</nav>\n"
               f'<nav epub:type="page-list"><ol><li><a href="{target(0)}">1</a></li></ol></nav>\n</body>\n</html>\n')
        made["OEBPS/nav.xhtml"] = nav.encode()
    return made


def novel(chapters: int, version: str) -> tuple[str, dict[str, bytes]]:
    """Returns the package and the files of a book in the usual layout of EPUB 2
    or EPUB 3, with its package at OEBPS/content.opf.
    """
    files: dict[str, bytes] = {"OEBPS/styles/main.css": b"p { margin: 0 }", "OEBPS/images/cover.jpg": b"jpeg"}
    manifest = ['<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
                '<item id="css" href="styles/main.css" media-type="text/css"/>']
    spine = []
    cover_properties = ' properties="cover-image"' if version == "3.0" else ""
    manifest.append(f'<item id="cover-image" href="images/cover.jpg" media-type="image/jpeg"{cover_properties}/>')
    if version == "3.0":
        manifest.append('<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>')
    names = []
    for number in range(chapters):
        name = f"text/chapter {number:03d}.xhtml" if number % 7 == 3 else f"text/chapter{number:03d}.xhtml"
        names.append(name)
        files["OEBPS/" + name] = f"<html>{number}</html>".encode()
        manifest.append(f'<item id="ch{number}" href="{name.replace(" ", "%20")}" media-type="application/xhtml+xml"/>')
        spine.append(f'<itemref idref="ch{number}"{" linear=" + chr(34) + "no" + chr(34) if number % 11 == 5 else ""}/>')
    files.update(tables(names, version == "3.0"))
    meta = '<meta name="cover" content="cover-image"/>' if version == "2.0" else ""
    package = (f'<?xml version="1.0" encoding="UTF-8"?>\n<package xmlns="http://www.idpf.org/2007/opf" '
               f'version="{version}" unique-identifier="uid">\n'
               '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">\n'
               f"<dc:title>A Novel of {chapters} Chapters\n   &amp; an Epilogue</dc:title>\n"
               "<dc:creator>Renée   Author</dc:creator><dc:creator>A Second</dc:creator>\n"
               f"<dc:language>en-GB</dc:language><dc:identifier id=\"uid\">urn:x</dc:identifier>{meta}\n</metadata>\n"
               "<manifest>\n" + "\n".join(manifest) + '\n</manifest>\n<spine toc="ncx">\n' + "\n".join(spine)
               + '\n</spine>\n<guide><reference type="cover" href="text/chapter000.xhtml"/></guide>\n</package>\n')
    return package, files


def books(work: Path) -> list[Path]:
    """Writes books of several kinds to `work`, and returns their paths."""
    made = []
    shuffle = random.Random(7)

    def add(name: str, package_path: str, package: str, files: dict[str, bytes], shuffled: bool = True,
            **names: str) -> None:
        write_book(work / name, package_path, package, files, shuffle if shuffled else None, **names)
        made.append(work / name)

    for version in ("2.0", "3.0"):
        package, files = novel(40, version)
        add(f"novel-{version}.epub", "OEBPS/content.opf", package, files)
    package, files = novel(600, "3.0")
    add("many-chapters.epub", "OEBPS/content.opf", package, files)
    package, files = novel(12, "2.0")
    add("in-order.epub", "OEBPS/content.opf", package, files, shuffled=False)

    # The package is at the top level of the book. It has the opf: prefix, a
    # doctype, and a byte order mark, which some editors add.
    package = ('﻿<?xml version="1.0"?>\n<!DOCTYPE package PUBLIC "+//ISBN 0-9673008-1-9//DTD OEB 1.2 Package//EN" '
               '"http://openebook.org/dtds/oeb-1.2/oebpkg12.dtd">\n'
               '<opf:package xmlns:opf="http://www.idpf.org/2007/opf" xmlns:dc="http://purl.org/dc/elements/1.1/">\n'
               "<opf:metadata><dc-metadata><dc:Title>Old &nbsp; Style</dc:Title><dc:Creator>Old Hand</dc:Creator>"
               "<dc:Language>de</dc:Language></dc-metadata></opf:metadata>\n<opf:manifest>\n"
               '<opf:item id="a" href="a.html" media-type="text/html"/>\n'
               '<opf:item id="b" href="sub/../b.html#top" media-type="text/html"/>\n'
               '<opf:item id="pic" href="/pictures/c.gif" media-type="image/gif"/>\n'
               '<opf:item id="font" href="f.otf" media-type="application/vnd.ms-opentype"/>\n'
               '<opf:item id="t" href="contents.ncx" media-type="application/x-dtbncx+xml"/>\n'
               "</opf:manifest>\n<opf:spine>\n"
               '<opf:itemref idref="b"/><opf:itemref idref="a"/><opf:itemref idref="font"/>'
               "</opf:spine>\n</opf:package>\n")
    add("old-style.epub", "book.opf", package,
        {"a.html": b"a", "b.html": b"b", "pictures/c.gif": b"gif", "f.otf": b"font", "contents.ncx": b"ncx"})

    # The nav of each of these books has no entries: it has no table of
    # contents, or its table has no list, or it is not XML. bn-epub must read
    # the book's NCX instead.
    ncx = ('<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>'
           '<navPoint><navLabel><text>From the NCX</text></navLabel><content src="a.xhtml#here"/></navPoint>'
           "</navMap></ncx>")
    for name, nav in (("nav-without-a-table.epub", "<html><body><p>No nav here.</p></body></html>"),
                      ("nav-without-entries.epub",
                       '<html xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><p>No list.</p>'
                       "</nav></body></html>"),
                      ("nav-not-xml.epub", "<html><body><nav>&nbsp; never closed")):
        package = ('<package xmlns="http://www.idpf.org/2007/opf"><metadata><title>Two tables</title></metadata>\n'
                   '<manifest>\n<item id="a" href="a.xhtml" media-type="application/xhtml+xml"/>\n'
                   '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>\n'
                   '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>\n</manifest>\n'
                   '<spine toc="ncx"><itemref idref="a"/></spine></package>\n')
        add(name, "package.opf", package, {"a.xhtml": b"a", "nav.xhtml": nav.encode(), "toc.ncx": ncx.encode()})

    # A package with faults: it lists a file that the book does not have and a
    # file on the web, gives two files one ID, names a page as the cover, and
    # names a table of contents that does not exist. Its spine names a document
    # that the manifest lacks.
    package = ('<package xmlns="http://www.idpf.org/2007/opf"><metadata><title>  Untidy  </title>'
               '<meta name="cover" content="page"/></metadata>\n<manifest>\n'
               '<item id="page" href="cover.xhtml" media-type="application/xhtml+xml"/>\n'
               '<item id="lost" href="lost.xhtml" media-type="application/xhtml+xml"/>\n'
               '<item id="web" href="https://example.com/x.xhtml" media-type="application/xhtml+xml"/>\n'
               '<item id="twice" href="one.xhtml" media-type="application/xhtml+xml"/>\n'
               '<item id="twice" href="two.xhtml" media-type="application/xhtml+xml"/>\n'
               '<item id="toc" href="toc.ncx" media-type="application/x-dtbncx+xml"/>\n'
               "</manifest>\n<spine toc=\"no-such-id\">\n"
               '<itemref idref="page"/><itemref idref="lost"/><itemref idref="web"/><itemref idref="twice"/>'
               '<itemref idref="nothing"/><itemref idref="page" linear="no"/>\n</spine></package>\n')
    add("untidy.epub", "deep/er/package.opf", package,
        {"deep/er/cover.xhtml": b"c", "deep/er/one.xhtml": b"1", "deep/er/two.xhtml": b"2", "deep/er/toc.ncx": b"n"})

    # Packages that do not name the cover as the standard requires. They give
    # the path of the picture, in several spellings, or only the picture's name
    # suggests that it is the cover. The book also has pictures that a less
    # strict rule would choose.
    pictures = {"OEBPS/art/a b.jpg": b"spaced", "OEBPS/art/plate.png": b"plate", "OEBPS/art/discover.jpg": b"word",
                "OEBPS/art/back-cover.jpg": b"back", "OEBPS/art/My_Cover-2.JPG": b"front", "OEBPS/art/cover.svg": b"drawn"}
    listed = "".join(f'<item id="p{number}" href="{name.removeprefix("OEBPS/").replace(" ", "%20")}"'
                     f' media-type="image/{"svg+xml" if name.endswith("svg") else name.lower().rsplit(".", 1)[-1]}"/>\n'
                     for number, name in enumerate(pictures))
    for name, content in (("cover-by-path", "art/plate.png"), ("cover-by-another-path", "./art/x/../A%20B.jpg#top"),
                          ("cover-by-a-drawings-path", "art/cover.svg"), ("cover-by-name", None),
                          ("cover-by-name-past-a-page", "text"), ("cover-elsewhere", "https://example.com/art/plate.png")):
        meta = f'<meta name="cover" content="{content}"/>' if content else ""
        package = (f'<package xmlns="http://www.idpf.org/2007/opf"><metadata><title>{name}</title>{meta}</metadata>\n'
                   '<manifest>\n<item id="text" href="cover.xhtml" media-type="application/xhtml+xml"/>\n'
                   f'{listed}</manifest>\n<spine><itemref idref="text"/></spine></package>\n')
        add(name + ".epub", "OEBPS/content.opf", package, {"OEBPS/cover.xhtml": b"<html/>", **pictures})

    # Unusual spellings of media types, and items without a media type, whose
    # kind bn-epub takes from the extension of the file's name.
    package = ('<package xmlns="http://www.idpf.org/2007/opf"><metadata><title>Types</title></metadata>\n<manifest>\n'
               '<item id="a" href="a.xhtml" media-type="text/x-oeb1-document"/>\n'
               '<item id="b" href="b.xhtml" media-type="application/xhtml+xml; charset=utf-8"/>\n'
               '<item id="c" href="c.xhtml" media-type=" Application/XHTML+xml "/>\n'
               '<item id="d" href="d%2EHTML?x=1#top"/>\n'
               '<item id="e" href="e.xml"/>\n'
               '<item id="f" href="f.xhtml" media-type="text/plain"/>\n'
               '<item id="g" href="g.xhtml" media-type=""/>\n'
               '<item id="s" href="s.css" media-type="text/x-oeb1-css"/>\n'
               '<item id="t" href="t.ncx"/>\n'
               '<item id="p" href="p.jpeg"/>\n'
               '<item id="h" href="sub/.xhtml"/>\n'
               '</manifest>\n<spine>\n'
               '<itemref idref="a"/><itemref idref="b"/><itemref idref="c"/><itemref idref="d"/>'
               '<itemref idref="e"/><itemref idref="f"/><itemref idref="g"/><itemref idref="s"/>'
               '<itemref idref="p"/><itemref idref="h"/>\n</spine></package>\n')
    add("types.epub", "package.opf", package,
        {"a.xhtml": b"a", "b.xhtml": b"b", "c.xhtml": b"c", "d.HTML": b"d", "e.xml": b"e", "f.xhtml": b"f",
         "g.xhtml": b"g", "s.css": b"s", "t.ncx": b"t", "p.jpeg": b"p", "sub/.xhtml": b"h"})

    # Names that are not ASCII, in a ZIP file that does not mark them as UTF-8,
    # as in some real books. The package and the table of contents write one
    # document's name directly and percent-encode the other's.
    escaped = "%E6%9C%AC%E6%96%87/%E3%83%A9%E3%82%A4%E3%82%BB%E3%83%B3%E3%82%B9.xhtml"
    package = ('<package xmlns="http://www.idpf.org/2007/opf" version="2.0">'
               '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>名前</dc:title>'
               "<dc:language>ja</dc:language></metadata>\n<manifest>\n"
               '<item id="one" href="本文/第一章.xhtml" media-type="application/xhtml+xml"/>\n'
               f'<item id="two" href="{escaped}" media-type="application/xhtml+xml"/>\n'
               '<item id="toc" href="目次.ncx" media-type="application/x-dtbncx+xml"/>\n'
               '</manifest>\n<spine toc="toc"><itemref idref="one"/><itemref idref="two"/></spine></package>\n')
    contents = ('<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>'
                '<navPoint><navLabel><text>第一章</text></navLabel><content src="本文/第一章.xhtml"/></navPoint>'
                f'<navPoint><navLabel><text>ライセンス</text></navLabel><content src="{escaped}#top"/></navPoint>'
                "</navMap></ncx>")
    add("unmarked-names.epub", "OEBPS/content.opf", package,
        {"OEBPS/本文/第一章.xhtml": b"<html/>", "OEBPS/本文/ライセンス.xhtml": b"<html/>",
         "OEBPS/目次.ncx": contents.encode()})
    unmark_names(made[-1])

    # The container, the package, and the table of contents write file names
    # with other capitals than the ZIP file does, as in a book from a file
    # system that ignores case. bn-epub ignores case only in ASCII letters, so
    # it does not find the last document.
    package = ('<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata><title>Cases</title>'
               "</metadata>\n<manifest>\n"
               '<item id="nav" href="Text/NAV.xhtml" media-type="application/xhtml+xml" properties="nav"/>\n'
               '<item id="pic" href="images/Cover.JPG" media-type="image/jpeg" properties="cover-image"/>\n'
               '<item id="one" href="text/Chapter1.xhtml" media-type="application/xhtml+xml"/>\n'
               '<item id="two" href="TEXT/chapter%202.XHTML" media-type="application/xhtml+xml"/>\n'
               '<item id="three" href="text/\u00c9t\u00e9.xhtml" media-type="application/xhtml+xml"/>\n'
               '</manifest>\n<spine><itemref idref="one"/><itemref idref="two"/><itemref idref="three"/>'
               "</spine></package>\n")
    nav = ('<html xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><ol>'
           '<li><a href="CHAPTER1.xhtml#Start">One</a></li><li><a href="../Text/Chapter%202.xhtml">Two</a></li>'
           '<li><a href="\u00e9t\u00e9.xhtml">Three</a></li></ol></nav></body></html>')
    add("other-cases.epub", "oebps/Package.OPF", package,
        {"OEBPS/text/nav.xhtml": nav.encode(), "OEBPS/images/cover.jpg": b"jpeg",
         "OEBPS/text/chapter1.xhtml": b"<html/>", "OEBPS/text/chapter 2.xhtml": b"<html/>",
         "OEBPS/text/\u00e9t\u00e9.xhtml": b"<html/>"},
        container_name="Meta-Inf/Container.XML", package_name="OEBPS/package.opf")
    return made


def info(tool: str, path: Path, *options: str, device: str | None = None) -> subprocess.CompletedProcess:
    return run(tool, "info", path, *options, env=environment_with({"BN_DEVICE": device}) if device else None)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        made = books(work)
        documents = 0
        tables_read = 0
        entries = 0
        for path in made:
            expected = package_lines(path)
            result = info(tool, path)
            expect(result.returncode == 0,
                   f"{path.name}: bn-epub exited with {result.returncode} and printed {result.stderr!r}")
            lines = result.stdout.decode("utf-8").splitlines()
            expect(len(lines) >= 2 and lines[-2].startswith("memory: ") and lines[-1].startswith("cost: "),
                   f"{path.name}: the last two lines are {lines[-2:]!r}, not the memory and cost lines")
            got = lines[:-2]
            for number, (mine, theirs) in enumerate(zip(got, expected)):
                expect(mine == theirs,
                       f"{path.name}: line {number + 1} is {mine!r}, and Python's reading has {theirs!r}")
            expect(len(got) == len(expected),
                   f"{path.name}: bn-epub printed {len(got)} lines, and Python's reading has {len(expected)}")
            documents += int(next(line for line in got if line.startswith("spine: ")).split()[1])

            # `bn-epub names` reads only the title, the author, and the cover.
            result = run(tool, "names", path)
            expect(result.returncode == 0,
                   f"{path.name}: bn-epub names exited with {result.returncode} and printed {result.stderr!r}")
            lines = result.stdout.decode("utf-8").splitlines()
            names = [line for line in expected if line.startswith(("title: ", "author: ", "cover: "))][:3]
            expect(lines[:-1] == names and lines[-1].startswith("cost: "),
                   f"{path.name}: bn-epub names printed {lines!r}, and Python's reading has {names!r}")

            # The table of contents that bn-epub chooses, and then each kind by
            # name.
            for option in (None, "--nav", "--ncx"):
                expected_toc = toc_lines(path, option[2:] if option else None)
                result = run(tool, "toc", path, *([option] if option else []))
                what = f"{path.name}: bn-epub toc {option or ''}".rstrip()
                if isinstance(expected_toc, str):
                    expect(result.returncode == 1 and expected_toc.encode() in result.stderr and result.stdout == b"",
                           f"{what} should report {expected_toc!r}, and exited with {result.returncode} "
                           f"and printed {result.stderr!r}")
                    continue
                expect(result.returncode == 0, f"{what} exited with {result.returncode} and printed {result.stderr!r}")
                lines = result.stdout.decode("utf-8").split("\n")
                expect(lines[-2].startswith("cost: ") and lines[-1] == "",
                       f"{what}: the last line is {lines[-2:]!r}, not the cost line")
                got_toc = lines[:-2]
                for number, (mine, theirs) in enumerate(zip(got_toc, expected_toc)):
                    expect(mine == theirs,
                           f"{what}: line {number + 1} is {mine!r}, and Python's reading has {theirs!r}")
                expect(len(got_toc) == len(expected_toc),
                       f"{what}: bn-epub printed {len(got_toc)} lines, and Python's reading has {len(expected_toc)}")
                tables_read += 1
                entries += len(expected_toc) - 3

        # The package reader finds the files of a book with many chapters, in no
        # order, in at most three passes over the ZIP directory. Two passes find
        # a file each by name, in steps, and the third finds the rest. The
        # package reader never calls ZipArchive::Find. It needs 16 bytes for
        # each file and 8 for each document of the spine.
        lines = info(tool, work / "many-chapters.epub").stdout.decode("utf-8").splitlines()
        expect("manifest: 604" in lines and "spine: 600" in lines,
               f"many-chapters.epub: wrong manifest or spine count in {lines[:12]!r}")
        expect(lines[-2] == f"memory: {604 * 16 + 600 * 8}", f"many-chapters.epub: wrong memory line {lines[-2]!r}")
        cost = dict(item.split("=") for item in lines[-1].split()[1:] if "=" in item)
        expect(cost["zip_finds"] == "0" and int(cost["zip_records"]) <= 3 * 607,
               f"many-chapters.epub: the cost was {lines[-1]!r}")

        # bn-epub must accept exactly this much memory, and reject the book with
        # less.
        result = info(tool, work / "many-chapters.epub", "--memory", str(604 * 16 + 600 * 8))
        expect(result.returncode == 0,
               f"bn-epub rejects many-chapters.epub in exactly enough memory: {result.stderr!r}")
        result = info(tool, work / "many-chapters.epub", "--memory", str(604 * 16 + 600 * 8 - 4))
        expect(result.returncode == 1 and b"no memory" in result.stderr and result.stdout == b"",
               f"bn-epub does not reject many-chapters.epub in too little memory: "
               f"{result.stderr!r} {result.stdout[:80]!r}")

        # Where BN_DEVICE names an X4 or an X3, bn-epub must reject a book whose
        # package needs more memory than that device provides, which is its
        # package budget and the memory that its importer lends. The first book
        # needs exactly that much. One more chapter needs 24 bytes more. bn-epub
        # must read that book where BN_DEVICE is unset or names one of the other
        # devices below, or where --memory provides enough.
        package, files = novel(2110, "3.0")
        write_book(work / "all-of-an-x4.epub", "OEBPS/content.opf", package, files, None)
        result = info(tool, work / "all-of-an-x4.epub", device="x4")
        expect(result.returncode == 0 and "memory: 50704" in result.stdout.decode("utf-8"),
               f"all-of-an-x4.epub with BN_DEVICE=x4: bn-epub exited with {result.returncode} and printed "
               f"{result.stderr!r}")
        package, files = novel(2111, "3.0")
        write_book(work / "more-than-an-x4.epub", "OEBPS/content.opf", package, files, None)
        for device, options, read in (("x4", (), False), ("x3", (), False), ("t5", (), True),
                                      ("a4", (), True), ("a4lite", (), True), ("metalio4", (), True),
                                      (None, (), True),
                                      ("x4", ("--memory", "1048576"), True)):
            result = info(tool, work / "more-than-an-x4.epub", *options, device=device)
            what = f"more-than-an-x4.epub with BN_DEVICE={device} {' '.join(options)}".rstrip()
            if read:
                expect(result.returncode == 0 and f"memory: {2115 * 16 + 2111 * 8}" in result.stdout.decode("utf-8"),
                       f"{what}: bn-epub exited with {result.returncode} and printed {result.stderr!r}")
            else:
                expect(result.returncode == 1 and b"no memory" in result.stderr,
                       f"{what}: bn-epub does not report no memory: it exited with {result.returncode} "
                       f"and printed {result.stderr!r}")

        with zipfile.ZipFile(work / "no-container.epub", "w") as archive:
            archive.writestr("content.opf", "<package/>")
        with zipfile.ZipFile(work / "no-package.epub", "w") as archive:
            archive.writestr("META-INF/container.xml", container("missing.opf"))
        with zipfile.ZipFile(work / "empty-spine.epub", "w") as archive:
            archive.writestr("META-INF/container.xml", container("content.opf"))
            archive.writestr("content.opf", "<package><metadata/><manifest/><spine/></package>")
        (work / "not-a-zip.epub").write_bytes(b"this is not a ZIP file at all" * 10)
        for name, why in (("no-container.epub", b"no container"), ("no-package.epub", b"no package"),
                          ("empty-spine.epub", b"not a package"), ("not-a-zip.epub", b"not a zip file"),
                          ("no-such-file.epub", b"cannot read")):
            result = info(tool, work / name)
            expect(result.returncode == 1 and why in result.stderr and result.stdout == b"",
                   f"{name}: bn-epub exited with {result.returncode} and printed {result.stderr!r}")
        # The number of tables that the tool must read:
        # - each novel's table by default and by its kind, of which an EPUB 3
        #   novel has two;
        # - the two of the book whose names are not marked as UTF-8;
        # - the nav of the book with other capitals, by default and by its kind;
        # - the NCX of the three books whose nav has no entries, by default and
        #   by its kind, and the one such nav that is an empty table.
        #
        # The other books have no valid table of contents.
        expect(tables_read == 21 and entries > 2_000,
               f"{tables_read} tables of contents were read, with {entries} entries")
        # Python's reading must find every file of this book, except the
        # document whose name differs in a letter that is not ASCII.
        cases = package_lines(work / "other-cases.epub")
        expect(cases[3:12] == ["package: oebps/Package.OPF", "manifest: 5", "cover: jpeg OEBPS/images/cover.jpg",
                               "nav: OEBPS/text/nav.xhtml", "ncx: -", "spine: 3", "+ xhtml OEBPS/text/chapter1.xhtml",
                               "+ xhtml OEBPS/text/chapter 2.xhtml", "+ xhtml ?"],
               f"other-cases.epub: Python's reading is {cases!r}")
        expect(toc_lines(work / "other-cases.epub", None)[1:4] == ["0\t0\tStart\tOne", "0\t1\t-\tTwo",
                                                                        "0\t-\t-\tThree"],
               "other-cases.epub: the nav's entries do not lead where they should")
        both = [toc_lines(work / "novel-3.0.epub", option) for option in ("nav", "ncx")]
        expect(both[0][1] == "0\t-\t-\tPart 1" and both[1][1] == "0\t0\t-\tPart 1"
               and both[0][2] == "1\t0\ts0\tChapter 0: The Tale"
               and both[1][2] == "1\t0\ts0\tChapter\u00a00: The Tale & Its Telling"
               and "1\t3\ts3\tChapter 3: The Tale" in both[0],
               f"novel-3.0.epub: the first entries are {both[0][1:3]!r} and {both[1][1:3]!r}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"{len(made)} books, {documents} documents, {tables_read} tables of contents with {entries} entries: bn-epub "
          f"agrees with Python's reading of all of them, and rejects 5 that are not books")
    return 0


if __name__ == "__main__":
    sys.exit(main())
