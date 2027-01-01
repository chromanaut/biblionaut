"""Reads a book's package and its tables of contents a second way, with Python's
zipfile and ElementTree.
"""

from __future__ import annotations

import posixpath
import re
import xml.etree.ElementTree as ET
import zipfile
import zlib
from collections.abc import Callable
from pathlib import Path
from urllib.parse import unquote, urlsplit

KINDS = {"application/xhtml+xml": "xhtml", "text/html": "xhtml", "text/css": "css", "application/x-dtbncx+xml": "ncx",
         "image/jpeg": "jpeg", "image/jpg": "jpeg", "image/png": "png", "image/gif": "gif", "image/svg+xml": "svg",
         "text/x-oeb1-document": "xhtml", "text/x-oeb1-css": "css"}
# The kind of an item that declares no media type, by the extension of its
# file's name.
ENDINGS = {".xhtml": "xhtml", ".html": "xhtml", ".htm": "xhtml", ".css": "css", ".ncx": "ncx", ".jpg": "jpeg",
           ".jpeg": "jpeg", ".png": "png", ".gif": "gif"}


def local(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def kind(media_type: str | None, href: str | None = None) -> str:
    if not media_type:
        # The name of the file, without its folders or anything after a "?" or a
        # "#". A name that is only an extension has no kind.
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
    """Returns an entry's name as the book intends it: the bytes in the ZIP
    file, decoded as UTF-8.

    zipfile decodes a name as UTF-8 only if the ZIP file marks it as UTF-8, and
    otherwise as code page 437. Some books have UTF-8 names that the ZIP file
    does not mark.
    """
    return info.orig_filename.encode("utf-8" if info.flag_bits & 0x800 else "cp437").decode("utf-8", "surrogateescape")


def folded(name: str | bytes) -> bytes:
    """Returns a name as the package reader compares it with another: its bytes,
    with the ASCII letters in lowercase.

    A book made on a system whose file names ignore case can name a file in a
    different case from its ZIP file, and the package reader still finds the
    file. The lower() of `bytes` changes only ASCII letters.
    """
    return (name if isinstance(name, bytes) else name.encode("utf-8", "surrogateescape")).lower()


def first_entries(archive: zipfile.ZipFile) -> dict[bytes, zipfile.ZipInfo]:
    """Returns the first entry of each name, in any case of ASCII letters, by
    its folded() name."""
    entries: dict[bytes, zipfile.ZipInfo] = {}
    for info in archive.infolist():
        entries.setdefault(folded(entry_name(info)), info)
    return entries


def tidy(element: ET.Element | None) -> str:
    return " ".join("".join(element.itertext()).split()) if element is not None else ""


def names_cover(item: ET.Element) -> bool:
    """Returns whether a picture's names say that it is the cover: a word of its
    id or of its file's name begins with "cover", and neither has the word
    "back"."""
    names = [item.get("id") or "", unquote(urlsplit(item.get("href")).path).rsplit("/", 1)[-1]]

    def has(pattern: str) -> bool:
        return any(re.search(pattern, name, re.ASCII | re.IGNORECASE) for name in names)

    return has(r"(?<![A-Z])cover") and not has(r"(?<![A-Z])back(?![A-Z])")


def cover_of(items: list[ET.Element], metadata: ET.Element, full: Callable[[str], str]) -> ET.Element | None:
    """Returns the manifest's item that is the book's cover, or None. `full`
    resolves a reference of the package.

    The cover is the item that the manifest marks, whatever its kind. If the
    manifest marks none, it is the picture whose id <meta name="cover"> gives,
    or else the picture whose path it gives. Otherwise, it is the first picture,
    other than an SVG, whose names say that it is the cover.
    """
    marked = next((e for e in items if "cover-image" in (e.get("properties") or "").split()), None)
    if marked is not None:
        return marked
    pictures = [e for e in items if kind_of_file(e) in ("jpeg", "png", "gif", "svg")]
    content = next((e.get("content") for e in metadata.iter()
                    if local(e.tag) == "meta" and e.get("name") == "cover" and e.get("content")), None)
    ways = []
    if content is not None:
        ways.append(lambda e: e.get("id") == content)
        if not urlsplit(content).scheme:
            ways.append(lambda e: folded(full(e.get("href"))) == folded(full(content)))
    ways.append(lambda e: kind_of_file(e) != "svg" and names_cover(e))
    return next((e for way in ways for e in pictures if way(e)), None)


def package_lines(path: Path) -> list[str]:
    """Returns the lines that bn-epub info should print for the book at `path`,
    except the last two.

    The last line returned is the checksum. This function computes it from
    separate lines, which have the same items but identify each file by its
    entry's offset, size, and checksum, as zipfile reports them, instead of by
    its name (epub/package_digest.h).
    """
    with zipfile.ZipFile(path) as archive:
        by_name = first_entries(archive)
        container = ET.fromstring(archive.read(by_name[folded("META-INF/container.xml")]))
        package_path = next(e.get("full-path") for e in container.iter() if local(e.tag) == "rootfile")
        # Declare the one HTML entity that occurs in titles, because the parser
        # would otherwise stop at it.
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
        """Returns the name of the item's file, as the ZIP file has it."""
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
        """Returns the offset, the size, and the checksum of the item's file."""
        info = found(item)
        return f"{info.header_offset} {info.file_size} {info.CRC:08x}" if info else None

    cover = cover_of(items, metadata, full)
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
    # No test makes a package that the firmware's package reader would cut
    # short.
    summed += [f"unknown: {unknown}", "cut short: 0"]
    lines.append(f"checksum: {zlib.crc32(''.join(line + chr(10) for line in summed).encode()):08x}")
    return lines


SPACE = re.compile(r"[ \t\r\n]+")


def label(element: ET.Element | None) -> str:
    """Returns the text of an entry, with each run of spaces, tabs, and line
    ends collapsed to one space. Other kinds of space stay as they are."""
    return SPACE.sub(" ", "".join(element.itertext())).strip(" ") if element is not None else ""


def toc_lines(path: Path, kind: str | None) -> list[str] | str:
    """Returns the lines that bn-epub toc should print for the book at `path`,
    except the last, or why it should refuse the book.

    `kind` is "nav", "ncx", or None for the table of contents that the firmware
    uses: the book's nav, or its NCX if the book has no nav or the nav has no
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
    """Does the work of toc_lines() for one kind. None selects the nav if the
    book has one, and otherwise the NCX."""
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
    # The checksum covers the entries' lines as they are printed
    # (epub/toc_digest.h).
    checksum = zlib.crc32("".join(line + "\n" for line in lines).encode("utf-8"))
    return [f"toc: {kind}", *lines, f"entries: {len(lines)}", f"checksum: {checksum:08x}"]
