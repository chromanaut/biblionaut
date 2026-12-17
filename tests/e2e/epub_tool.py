#!/usr/bin/env python3
"""End-to-end check of bn-epub, and through it of the package reader, run by CTest.

The unit tests state what the package reader should produce for packages
written for them. Here the test makes books the way real books are made,
with Python's zipfile module, and compares, line for line, what bn-epub
reports for each with what Python's own XML parser finds in the same book:
the title, the author, the language, the cover, the tables of contents,
and every document of the spine in order; and then every entry of each
table of contents, with the document it points into.

usage: epub_tool.py BN_EPUB WORK_DIR
"""

from __future__ import annotations

import os
import posixpath
import random
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile
import zlib
from pathlib import Path
from urllib.parse import unquote, urlsplit

KINDS = {"application/xhtml+xml": "xhtml", "text/html": "xhtml", "text/css": "css", "application/x-dtbncx+xml": "ncx",
         "image/jpeg": "jpeg", "image/jpg": "jpeg", "image/png": "png", "image/gif": "gif", "image/svg+xml": "svg",
         "text/x-oeb1-document": "xhtml", "text/x-oeb1-css": "css"}
# The kind of an item that declares no media type, by the ending of its file's name.
ENDINGS = {".xhtml": "xhtml", ".html": "xhtml", ".htm": "xhtml", ".css": "css", ".ncx": "ncx", ".jpg": "jpeg",
           ".jpeg": "jpeg", ".png": "png", ".gif": "gif"}


class Failure(Exception):
    pass


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


def local(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def kind(media_type: str | None, href: str | None = None) -> str:
    if not media_type:
        # The file's own name as the book's files have it, after the folders
        # it is in and without anything after a "?" or "#": a name that is
        # only an ending has no kind.
        name = unquote(urlsplit(href or "").path).lower().rsplit("/", 1)[-1]
        return next((ENDINGS[ending] for ending in ENDINGS if name.endswith(ending) and len(name) > len(ending)),
                    "other")
    name = media_type.split(";")[0].strip(" \t\n\r").lower()
    if name in KINDS:
        return KINDS[name]
    return "font" if any(word in name for word in ("font", "opentype", "truetype")) else "other"


def kind_of_file(item: ET.Element) -> str:
    return kind(item.get("media-type"), item.get("href"))


def entry_name(info: zipfile.ZipInfo) -> str:
    """An entry's name as the book intends it: the bytes in the ZIP file, decoded as UTF-8.

    zipfile decodes a name as UTF-8 only where the ZIP file marks it as
    UTF-8, and as code page 437 where it does not. Some books have names in
    UTF-8 in ZIP files that do not mark them so.
    """
    return info.orig_filename.encode("utf-8" if info.flag_bits & 0x800 else "cp437").decode("utf-8", "surrogateescape")


def folded(name: str | bytes) -> bytes:
    """A name as the package reader compares it with another: its bytes, with each ASCII capital as its small letter.

    A book made where file names ignore case can name a file in another
    case than its ZIP file does, and the package reader finds it. bytes'
    lower() changes ASCII letters only.
    """
    return (name if isinstance(name, bytes) else name.encode("utf-8", "surrogateescape")).lower()


def first_entries(archive: zipfile.ZipFile) -> dict[bytes, zipfile.ZipInfo]:
    """The first entry of each name, in any case of ASCII letters, by its name folded()."""
    entries: dict[bytes, zipfile.ZipInfo] = {}
    for info in archive.infolist():
        entries.setdefault(folded(entry_name(info)), info)
    return entries


def tidy(element: ET.Element | None) -> str:
    return " ".join("".join(element.itertext()).split()) if element is not None else ""


def reference(path: Path) -> list[str]:
    """What bn-epub info should print for the book at `path`, except its last two lines.

    The line before those is the checksum, which this function computes from
    separate lines: the same items, with each file identified not by its
    name but by its entry's offset, its size and its contents' checksum, as
    zipfile reports them (epub/package_digest.h).
    """
    with zipfile.ZipFile(path) as archive:
        by_name = first_entries(archive)
        container = ET.fromstring(archive.read(by_name[folded("META-INF/container.xml")]))
        package_path = next(e.get("full-path") for e in container.iter() if local(e.tag) == "rootfile")
        # Declare to the parser the one HTML entity that occurs in titles,
        # at which it would otherwise stop.
        parser = ET.XMLParser()
        parser.entity["nbsp"] = " "
        parser.feed(archive.read(by_name[folded(package_path)]))
        package = parser.close()
    base = posixpath.dirname(package_path)

    def full(href: str) -> str:
        path = unquote(urlsplit(href).path)
        if path.startswith("/"):
            return posixpath.normpath(path.lstrip("/"))
        return posixpath.normpath(posixpath.join(base, path))

    def found(item: ET.Element | None) -> zipfile.ZipInfo | None:
        return by_name.get(folded(full(item.get("href")))) if item is not None else None

    def where(item: ET.Element | None) -> str | None:
        """The name of the item's file, as the ZIP file has it."""
        return entry_name(found(item)) if found(item) else None

    metadata = next(e for e in package if local(e.tag) == "metadata")

    def first(tag: str) -> ET.Element | None:
        return next((e for e in metadata.iter() if local(e.tag).lower() == tag and tidy(e)), None)

    items = [e for e in package.iter() if local(e.tag) == "item" and e.get("href") and not urlsplit(e.get("href")).scheme]
    by_id: dict[str, ET.Element] = {}
    for item in items:
        if item.get("id"):
            by_id.setdefault(item.get("id"), item)
    lines = [f"title: {tidy(first('title')) or '-'}", f"author: {tidy(first('creator')) or '-'}",
             f"language: {tidy(first('language')) or '-'}", f"package: {package_path}", f"manifest: {len(items)}"]
    summed = list(lines)

    def entry(item: ET.Element | None) -> str | None:
        """The item's file as three numbers."""
        info = found(item)
        return f"{info.header_offset} {info.file_size} {info.CRC:08x}" if info else None

    cover = next((e for e in items if "cover-image" in (e.get("properties") or "").split()), None)
    if cover is None:
        meta = next((e for e in metadata.iter() if local(e.tag) == "meta" and e.get("name") == "cover"
                     and e.get("content")), None)
        named = by_id.get(meta.get("content")) if meta is not None else None
        if named is not None and kind_of_file(named) in ("jpeg", "png", "gif", "svg"):
            cover = named
    lines.append(f"cover: {kind_of_file(cover)} {where(cover)}" if where(cover) else "cover: -")
    summed.append(f"cover: {kind_of_file(cover)} {entry(cover)}" if where(cover) else "cover: -")
    nav = next((e for e in items if "nav" in (e.get("properties") or "").split()), None)
    lines.append(f"nav: {where(nav) or '-'}")
    summed.append(f"nav: {entry(nav) or '-'}")
    spine = next(e for e in package if local(e.tag) == "spine")
    ncx = by_id.get(spine.get("toc")) if spine.get("toc") else None
    if ncx is None:
        ncx = next((e for e in items if kind_of_file(e) == "ncx"), None)
    lines.append(f"ncx: {where(ncx) or '-'}")
    summed.append(f"ncx: {entry(ncx) or '-'}")
    documents = [e for e in spine if local(e.tag) == "itemref" and e.get("idref") in by_id]
    lines.append(f"spine: {len(documents)}")
    summed.append(lines[-1])
    for document in documents:
        item = by_id[document.get("idref")]
        start = f"{'-' if document.get('linear') == 'no' else '+'} {kind_of_file(item)} "
        lines.append(start + (where(item) or "?"))
        summed.append(start + (entry(item) or "?"))
    unknown = sum(1 for e in spine if local(e.tag) == "itemref" and e.get("idref") and e.get("idref") not in by_id)
    if unknown:
        lines.append(f"unknown: {unknown}")
    # None of the books made here has a package that is cut short.
    summed += [f"unknown: {unknown}", "cut short: 0"]
    lines.append(f"checksum: {zlib.crc32(''.join(line + chr(10) for line in summed).encode()):08x}")
    return lines


SPACE = re.compile(r"[ \t\r\n]+")


def label(element: ET.Element | None) -> str:
    """The text of an entry, with every run of spaces and line ends made one space (not other kinds of space)."""
    return SPACE.sub(" ", "".join(element.itertext())).strip(" ") if element is not None else ""


def toc_reference(path: Path, kind: str | None) -> list[str] | str:
    """What bn-epub toc should print for the book at `path`, except its last line; or why it should refuse the book.

    `kind` is "nav", "ncx", or None for the one that the book is read by:
    its nav if it has one, and its NCX if it has no nav or its nav has no
    entries.
    """
    table = toc_of_kind(path, kind)
    if kind is None and (table == "not a table of contents" or (isinstance(table, list) and table[0] == "toc: nav"
                                                                and table[-2] == "entries: 0")):
        ncx = toc_of_kind(path, "ncx")
        if ncx != "no table of contents":
            return ncx
    return table


def toc_of_kind(path: Path, kind: str | None) -> list[str] | str:
    """toc_reference() for one kind: for None, the nav if the book has one, and the NCX if not."""
    with zipfile.ZipFile(path) as archive:
        names = first_entries(archive)
        root = ET.fromstring(archive.read(names[folded("META-INF/container.xml")]))
        package_path = next(e.get("full-path") for e in root.iter() if local(e.tag) == "rootfile")
        parser = ET.XMLParser()
        parser.entity["nbsp"] = " "
        parser.feed(archive.read(names[folded(package_path)]))
        package = parser.close()

        def full(base: str, href: str) -> str:
            file = unquote(urlsplit(href).path)
            return posixpath.normpath(file.lstrip("/") if file.startswith("/") else posixpath.join(base, file))

        base = posixpath.dirname(package_path)
        items = [e for e in package.iter() if local(e.tag) == "item" and e.get("href") and not urlsplit(e.get("href")).scheme]
        by_id: dict[str, ET.Element] = {}
        for item in items:
            if item.get("id"):
                by_id.setdefault(item.get("id"), item)
        spine_element = next(e for e in package if local(e.tag) == "spine")
        spine = [folded(full(base, by_id[e.get("idref")].get("href"))) for e in spine_element
                 if local(e.tag) == "itemref" and e.get("idref") in by_id]
        nav = next((e for e in items if "nav" in (e.get("properties") or "").split()), None)
        ncx = by_id.get(spine_element.get("toc")) if spine_element.get("toc") else None
        if ncx is None:
            ncx = next((e for e in items if kind_of_file(e) == "ncx"), None)
        files = {name: full(base, item.get("href")) for name, item in (("nav", nav), ("ncx", ncx))
                 if item is not None and folded(full(base, item.get("href"))) in names}
        if kind is None:
            kind = "nav" if "nav" in files else "ncx"
        if kind not in files:
            return "no table of contents"
        own = files[kind]
        try:
            table = ET.fromstring(archive.read(names[folded(own)]))
        except ET.ParseError:
            return "not a table of contents"

    lines: list[str] = []

    def entry(depth: int, text: ET.Element | None, reference: str | None) -> None:
        document = fragment = "-"
        if reference is not None and not urlsplit(reference).scheme:
            parts = urlsplit(reference)
            file = full(posixpath.dirname(own), reference) if parts.path else own if parts.fragment else None
            if file is not None and folded(file) in spine:
                document = str(spine.index(folded(file)))
                fragment = unquote(parts.fragment) or "-"
        lines.append(f"{depth}\t{document}\t{fragment}\t{label(text)}")

    if kind == "ncx":
        maps = [e for e in table.iter() if local(e.tag) == "navMap"]
        if not maps:
            return "not a table of contents"

        def points(element: ET.Element, depth: int) -> None:
            for point in element:
                if local(point.tag) != "navPoint":
                    continue
                text = next((e for e in point.iter() if local(e.tag) == "text"), None)
                content = next((e for e in point if local(e.tag) == "content"), None)
                entry(depth, text, content.get("src") if content is not None else None)
                points(point, depth + 1)

        points(maps[0], 0)
    else:
        tocs = [e for e in table.iter() if local(e.tag) == "nav"
                and any(local(name) == "type" and "toc" in value.split() for name, value in e.attrib.items())]
        if not tocs:
            return "not a table of contents"

        def lists(element: ET.Element, depth: int) -> None:
            for child in element:
                if local(child.tag) not in ("ol", "ul"):
                    continue
                for item in child:
                    head = next((e for e in item if local(e.tag) in ("a", "span")), None)
                    if head is not None:
                        entry(depth, head, head.get("href"))
                    lists(item, depth + 1)

        lists(tocs[0], 0)
    # The checksum is of the entries' lines as they are (epub/toc_digest.h).
    checksum = zlib.crc32("".join(line + "\n" for line in lines).encode("utf-8"))
    return [f"toc: {kind}", *lines, f"entries: {len(lines)}", f"checksum: {checksum:08x}"]


def container(package_path: str) -> str:
    return ('<?xml version="1.0"?>\n<container version="1.0" '
            'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
            f'<rootfile full-path="{package_path}" media-type="application/oebps-package+xml"/>'
            "</rootfiles></container>\n")


def write_book(path: Path, package_path: str, package: str, files: dict[str, bytes], order: random.Random | None,
               container_name: str = "META-INF/container.xml", package_name: str | None = None) -> None:
    """A ZIP file of the book, its files in the order given, or shuffled by `order`.

    The container is `container_name` in the ZIP file, and the package
    `package_name`, which is the path that the container gives unless it is
    named.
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
    """Clears, in every header of the ZIP file at `path`, the bit that marks its names as UTF-8."""
    data = bytearray(path.read_bytes())
    with zipfile.ZipFile(path) as archive:
        at = archive.start_dir
        for info in archive.infolist():
            data[info.header_offset + 7] &= 0xF7  # Bit 11 of the flags, in the entry's own header...
            assert data[at:at + 4] == b"PK\x01\x02"
            data[at + 9] &= 0xF7  # ...and in its record in the directory.
            at += 46 + int.from_bytes(data[at + 28:at + 30], "little") + int.from_bytes(data[at + 30:at + 32], "little") \
                + int.from_bytes(data[at + 32:at + 34], "little")
    path.write_bytes(data)


def tables(names: list[str], with_nav: bool) -> dict[str, bytes]:
    """The tables of contents of a book of these chapters, in parts of ten chapters: an NCX, and a nav if requested.

    The two differ. The NCX's parts point at their first chapter; the nav's
    parts are headings with no link. The entry for every third chapter
    points at a place within it.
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
    """A book of `chapters` chapters as EPUB 2 or EPUB 3 lays one out, its package at OEBPS/content.opf."""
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
    """Books of several kinds, written to `work`."""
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

    # The package at the top level of the book, with the opf: prefix, a byte
    # order mark at its start, which some editors add, and a doctype.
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

    # A nav that gives no entry, in a book that has an NCX as well: one with
    # no table of contents in it, one whose table has no list, and one that
    # is not XML. The book is read by its NCX.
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

    # Faults: a file that the package lists and the book does not have,
    # documents that the spine names and the manifest does not, a file
    # elsewhere on the web, two files with one id, a cover that is a page
    # rather than a picture, and a table of contents that the spine misnames.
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

    # Media types written in other ways, and items that declare none: the
    # kind of such an item is the one its file's name ends in.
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

    # Names that are not ASCII, in a ZIP file that does not mark them as
    # UTF-8, as in some real books. The package and the table of contents
    # name one document directly and the other percent-encoded.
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

    # A book made where file names ignore case: its container, its package
    # and its table of contents name files in other cases than the ZIP file
    # does. A letter beyond ASCII must be in its own case, so the last
    # document is not found.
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
    environment = {name: value for name, value in os.environ.items() if name != "BN_DEVICE"}
    if device is not None:
        environment["BN_DEVICE"] = device
    return subprocess.run([tool, "info", str(path), *options], capture_output=True, check=False, env=environment)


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
            expected = reference(path)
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

            # Its tables of contents: the one it is read by, and each kind by name.
            for option in (None, "--nav", "--ncx"):
                expected_toc = toc_reference(path, option[2:] if option else None)
                result = subprocess.run([tool, "toc", str(path), *([option] if option else [])], capture_output=True,
                                        check=False)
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

        # What it costs: the package reader finds the files of a book of 600
        # chapters, stored in no order, in at most three passes over the
        # directory (two files looked up by name, a piece at a time, and one
        # pass for the rest), with no call to the ZIP reader's own search,
        # and in 16 bytes for each file and 8 for each document.
        lines = info(tool, work / "many-chapters.epub").stdout.decode("utf-8").splitlines()
        expect("manifest: 604" in lines and "spine: 600" in lines,
               f"many-chapters.epub: wrong manifest or spine count in {lines[:12]!r}")
        expect(lines[-2] == f"memory: {604 * 16 + 600 * 8}", f"many-chapters.epub: wrong memory line {lines[-2]!r}")
        cost = dict(item.split("=") for item in lines[-1].split()[1:] if "=" in item)
        expect(cost["zip_finds"] == "0" and int(cost["zip_records"]) <= 3 * 607,
               f"many-chapters.epub: the cost was {lines[-1]!r}")

        # With less memory than that, bn-epub rejects the book, and with
        # exactly that much it does not.
        result = info(tool, work / "many-chapters.epub", "--memory", str(604 * 16 + 600 * 8))
        expect(result.returncode == 0,
               f"bn-epub rejects many-chapters.epub in exactly enough memory: {result.stderr!r}")
        result = info(tool, work / "many-chapters.epub", "--memory", str(604 * 16 + 600 * 8 - 4))
        expect(result.returncode == 1 and b"no memory" in result.stderr and result.stdout == b"",
               f"bn-epub does not reject many-chapters.epub in too little memory: "
               f"{result.stderr!r} {result.stdout[:80]!r}")

        # bn-epub rejects a book whose package needs more memory than an X4
        # provides (24,576 bytes and the 26,000 that its importer lends) where
        # BN_DEVICE names an X4 or an X3, and reads it where BN_DEVICE names a
        # T5 or is not set, or where --memory allows enough. A book of 2,104
        # chapters and 4 other files leaves 16 bytes free. One more chapter
        # needs 24 bytes.
        package, files = novel(2104, "3.0")
        write_book(work / "all-of-an-x4.epub", "OEBPS/content.opf", package, files, None)
        result = info(tool, work / "all-of-an-x4.epub", device="x4")
        expect(result.returncode == 0 and "memory: 50560" in result.stdout.decode("utf-8"),
               f"all-of-an-x4.epub with BN_DEVICE=x4: bn-epub exited with {result.returncode} and printed "
               f"{result.stderr!r}")
        package, files = novel(2105, "3.0")
        write_book(work / "more-than-an-x4.epub", "OEBPS/content.opf", package, files, None)
        for device, options, read in (("x4", (), False), ("x3", (), False), ("t5", (), True), (None, (), True),
                                      ("x4", ("--memory", "1048576"), True)):
            result = info(tool, work / "more-than-an-x4.epub", *options, device=device)
            what = f"more-than-an-x4.epub with BN_DEVICE={device} {' '.join(options)}".rstrip()
            if read:
                expect(result.returncode == 0 and f"memory: {2109 * 16 + 2105 * 8}" in result.stdout.decode("utf-8"),
                       f"{what}: bn-epub exited with {result.returncode} and printed {result.stderr!r}")
            else:
                expect(result.returncode == 1 and b"no memory" in result.stderr,
                       f"{what}: bn-epub does not report no memory: it exited with {result.returncode} "
                       f"and printed {result.stderr!r}")

        # bn-epub rejects what is not a book, and reports why.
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
        # Twenty-one tables read: each novel's table by default and by its
        # kind, where the EPUB 3 novels have two kinds, which differ; the two
        # of the book whose names are not marked as UTF-8; the nav of the book
        # that names its files in other cases, by default and by its kind;
        # and, of the three books whose nav gives no entry, the NCX by default
        # and by its kind, and the one nav that is a table with nothing in it.
        # In the other books, the files in their place are not tables of
        # contents at all.
        expect(tables_read == 21 and entries > 2_000,
               f"{tables_read} tables of contents were read, with {entries} entries")
        # The book that names its files in other cases has each of them but
        # the one whose name differs in a letter beyond ASCII, and its nav
        # leads to them, whichever case its links use.
        cases = reference(work / "other-cases.epub")
        expect(cases[3:12] == ["package: oebps/Package.OPF", "manifest: 5", "cover: jpeg OEBPS/images/cover.jpg",
                               "nav: OEBPS/text/nav.xhtml", "ncx: -", "spine: 3", "+ xhtml OEBPS/text/chapter1.xhtml",
                               "+ xhtml OEBPS/text/chapter 2.xhtml", "+ xhtml ?"],
               f"other-cases.epub: Python's reading is {cases!r}")
        expect(toc_reference(work / "other-cases.epub", None)[1:4] == ["0\t0\tStart\tOne", "0\t1\t-\tTwo",
                                                                        "0\t-\t-\tThree"],
               "other-cases.epub: the nav's entries do not lead where they should")
        both = [toc_reference(work / "novel-3.0.epub", option) for option in ("nav", "ncx")]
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
