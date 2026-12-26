#!/usr/bin/env python3
"""Compares what the book tools report about real books with Python's reading of each book.

bn-zip, bn-xml, bn-epub, bn-css, bn-png, bn-gif, bn-jpeg, bn-bundle and
bn-pages run the firmware's own code on one file. This script runs them
over every EPUB under the folders it is given, and compares, book by book:

  - bn-zip with Python's zipfile: every entry of the directory, every
    entry's contents by its checksum, and a few entries byte for byte;
  - bn-xml with Python's expat: every XML document, event for event;
  - bn-epub info with ElementTree's reading of the package;
  - bn-epub toc with a reading of each table of contents the book has;
  - bn-css with a second reading of every style sheet, line for line;
  - bn-css sheets with a second implementation that finds the style sheets
    each document asks for: the sheets its head links, each after the
    sheets it imports, and its own `<style>` rules, in their order, and
    the items that the search skipped, by kind;
  - bn-css sheets --spine with the same implementation for the documents
    of the book's spine, in reading order, as someone reading the book
    reaches them: by the checksum of the sheets that every document
    receives, which this script computes from the second implementation;
    and the tool must reach the same checksum whether it opens each
    document from the place that the package records or finds the
    document by its name;
  - bn-css document with a second computation of what the rules assign
    each element, on the first few documents of the book, each with the
    sheets that the second implementation finds for it; bn-css document
    --styles with a second computation of each element's resulting style,
    with the values it inherits from the element that contains it and the
    defaults of its element type, on the same documents; and bn-css
    document --blocks with a second computation of the blocks that each of
    those documents produces, with each block's record and how its text is
    laid out;
  - bn-png book with a second reading of every PNG picture: its header, the
    status that the reading ended with, and the checksum of every row of
    gray;
  - bn-gif book with a second reading of every GIF picture: its header, the
    status that the reading ended with, the extensions it skipped, and the
    checksum of every row of gray;
  - bn-jpeg book with a second reading of every JPEG picture, both read at
    an eighth of their size: its header, the status that the reading ended
    with, what it skipped, and the checksum of every row of gray, which at
    an eighth both readings compute in whole numbers, so that it matches
    byte for byte; and for a progressive picture, which both read by every
    scan that holds Y, how many scans they decoded and left out;
  - bn-bundle make with a second reading of the bundle that it builds from
    the book, at the offsets that the format defines: what its header page
    records about the EPUB, its strings, a record for every document of the
    spine and every picture, and every entry of its table of contents, each
    compared with the book as zipfile and ElementTree read it; and
    bn-bundle info with what that reading produces;
  - bn-bundle import with a second reading of the state in which each
    document of the spine ends as a chapter: whole where Python's expat
    reads the document to its end; where it does not, whole if the
    importer's parser repaired the mistakes, or cut short or refused as not
    XML; refused where the book has no such file, and no document where the
    item's media type is not XHTML. It also compares each
    chapter's pictures, which a second reader of the segment format reads
    from the chapter's segment: they must appear in their order among
    those that Python's expat finds in the document (each img by its src
    and each image by its href), each with the number that the manifest
    assigns to the file its address points to, and with the size that a
    second reading of its file finds (for a drawing, only where its lengths
    are whole numbers of pixels);
  - bn-pages walk against itself, on the first few chapters of each book
    that are not long (every chapter with --walk-all): each page going down
    from the chapter's first line, the page above each, and the page opened
    at a place in each line must agree, and the chapter must have the
    blocks and the characters that the import reported.

It also counts, without comparing them with anything, the paragraphs and
the ids of every document of each book's spine. A paragraph is what
tools/layout-text.py treats as one: the text between the starts and ends
of block elements. Its size is that text in UTF-8, with each run of white
space as one space and each br as a line end; text inside head, script,
style, svg or math is not part of it. An id is the value of any element's
id, or of an a's name where the a has no id, counted once in a document.
One line reports, book by book, a document's largest paragraph, the most
paragraphs in a document and the most ids in a document.

The second readings of the ZIP file, the documents, the package, the style
sheets, the pictures and the bundle, the second implementation that finds
a document's sheets, and the second computation of the cascade are the
ones that the end-to-end tests use on the books they generate
(tests/e2e/reference).
The reading of a table of contents is in this script, since real tables do
things that the tests' own tables do not.

With --css-report, it also reports what the CSS reader skips in the
books' style sheets: each kind of item that it skipped, and the
properties, pseudo-classes and at-rules that it skipped most often, each
with how many times and in how many books. It reports the memory that a
book's rules need: the size of a table of all of them, book by book. It
reports what the documents ask for: how many sheets, how many documents
have rules of their own, and each kind of item that the search for the
sheets skipped, with how many times and in how many books. And it reports
how many reads of the file the tool needs to find the sheets of a spine's
documents, with each document opened from its place and with each found
by its name.

With --document-report, it reports more about the documents of the spines:
how large they are, how many paragraphs and ids each has, how long the
names of its ids are, how many have a paragraph over each of a few sizes,
and which documents of which books have the most of each.

Some of what a tool may get wrong, only the cascade knows to be wrong: a
chapter has no cell and no picture for what a style sheet hides, and hidden
content can shift the cells after it. So the script counts what a chapter
lacks and what it did not compare, and these counts fail nothing by
themselves. In a folder that holds a file named NOT-COMPARED, they do: the
file states each count for each book beside or below it, and a book whose
counts differ from the stated ones is reported as different. A count with
no line there is 0.

The script also has bn-bundle make each bundle again with the memory that
an X4 provides, as little as any device does, and lists the books that
bn-bundle refuses to make with it. That is a limit of the device, not a
difference, and fails nothing.

The script also checks a folder that holds a file named SHA256SUMS against
that file: every file it lists must be present and unchanged, and every
EPUB beside or below it must be listed.

With --walk-all, the script walks every chapter of every book, not just the
first few short ones: that takes seconds per book with the optimized tools,
and minutes with the others.

usage: tools/check-books.py [--tools BUILD] [--zip BN_ZIP] [--xml BN_XML] [--epub BN_EPUB] [--css BN_CSS]
                            [--png BN_PNG] [--gif BN_GIF] [--jpeg BN_JPEG] [--bundle BN_BUNDLE]
                            [--pages BN_PAGES]
                            [--css-report] [--document-report] [--walk-all] [--jobs N]
                            FOLDER_OR_FILE...

BUILD is the build folder that holds the tools (default: build/host-release
if it has them, or else build/host). The other options name each of the
nine tools separately.

Exits with 0 if everything agreed, 1 if anything did not, and 2 if it
could not start.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import importlib.util
import os
import posixpath
import re
import sys
import tempfile
import xml.etree.ElementTree as ET
import xml.parsers.expat
import zipfile
import zlib
from collections import Counter
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote_to_bytes

REPOSITORY = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPOSITORY / "tests" / "e2e"))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import bundle_tool  # noqa: E402  (found through the path set just above)
import reference.blocks  # noqa: E402
import reference.bundle  # noqa: E402
import reference.css  # noqa: E402
import reference.css_cascade  # noqa: E402
import reference.gif  # noqa: E402
import reference.jpeg  # noqa: E402
import reference.png  # noqa: E402
import reference.segment  # noqa: E402
import reference.sheets  # noqa: E402
import reference.styles  # noqa: E402
import reference.xml_events  # noqa: E402
import sheets_tool  # noqa: E402
import zip_tool  # noqa: E402
from reference.package import entry_name, first_entries, folded, kind_of_file, package_lines  # noqa: E402
from support import Failure, environment_with, run  # noqa: E402

XML_SUFFIXES = (".xhtml", ".html", ".htm", ".xml", ".opf", ".ncx")
SPACE = re.compile(r"[ \t\r\n]+")
MAX_LABEL = 256
MAX_FRAGMENT = 128
# The second computation of the cascade tries everything, and is slow, so
# it receives at most this many documents of each book, with at most this
# many elements between them, from among the book's first files.
MAX_CASCADE_DOCUMENTS = 6
MAX_CASCADE_ELEMENTS = 1500
MAX_CASCADE_LOOKED_AT = 40
# The report names this many documents for each figure it ranks, and counts
# the documents with a paragraph over each of these sizes.
MOST_NAMED = 5
# How many of a book's chapters the script walks, and the most characters a
# walked chapter may have: a walk lays out a chapter several times over, and
# the tools built with sanitizers take a second for a few thousand
# characters.
MAX_WALKED_CHAPTERS = 3
NO_PICTURE = 65535  # The number of a picture the book does not have.
MAX_WALKED_CHARACTERS = 12000
PARAGRAPH_SIZES = (4096, 8192, 16384, 32768, 65536)
# What the script counts about a book where it compares nothing: what Python
# finds in the documents and the chapters do not have, and what was not
# compared. Each has the name that a file named NOT-COMPARED states it under,
# and the figure that the checks count it in.
NOT_COMPARED = {
    "cells-not-written": "chapter cells not written",
    "chapters-with-cells-not-compared": "chapter tables not compared",
    "pictures-not-written": "chapter pictures not written",
    "sizes-not-compared": "chapter sizes not compared",
    "chapters-short-of-memory": "chapters short of memory",
    "chapters-repaired": "chapters repaired",
    "book-chapters-not-compared": "chapters not compared",
    "book-contents-not-compared": "bundle contents not compared",
    "book-sheets-not-compared": "sheets_not_compared",
    "book-spine-sheets-not-compared": "spine_not_compared",
    "documents-with-cascade-not-compared": "cascade_not_compared",
    "documents-with-blocks-not-compared": "blocks_not_compared",
}


def script_beside(name: str):
    """One of the scripts beside this one, as a module. Their names have a hyphen, which `import` does not accept."""
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), Path(__file__).resolve().parent / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


layout_text = script_beside("layout-text")


def local(tag: object) -> str:
    return tag.rsplit("}", 1)[-1] if isinstance(tag, str) else ""


def parsed(data: bytes) -> ET.Element:
    """A document as ElementTree reads it, with the one HTML entity that books use outside their chapters."""
    parser = ET.XMLParser()
    parser.entity["nbsp"] = " "
    parser.feed(data)
    return parser.close()


def resolved(base: bytes, reference: str) -> bytes | None:
    """The book's file that a reference points to, from the folder `base`; None if it points to none."""
    reference = re.split(r"[#?]", reference, maxsplit=1)[0]
    if not reference or reference.startswith("//") or re.match(r"[A-Za-z][A-Za-z0-9+.\-]*:", reference):
        return None
    parts = [] if reference.startswith("/") else [part for part in base.split(b"/") if part]
    for raw in reference.split("/"):
        part = unquote_to_bytes(raw)
        if part in (b"", b"."):
            continue
        if part == b"..":
            if parts:
                parts.pop()
            continue
        parts.append(part)
    return b"/".join(parts) or None


def label_of(element: ET.Element) -> bytes:
    """An entry's label: its text with each run of spaces as one space, cut to at most 256 bytes."""
    label = SPACE.sub(" ", "".join(element.itertext())).strip(" ").encode("utf-8")
    if len(label) > MAX_LABEL:
        label = label[:MAX_LABEL]
        while label:  # Drop a character that the cut split.
            try:
                label.decode("utf-8")
                break
            except UnicodeDecodeError:
                label = label[:-1]
    return label.rstrip(b" ")


def printable(text: bytes) -> bytes:
    """As bn-epub prints a label: control characters and the backslash by their numbers."""
    return b"".join(b"\\x%02X" % byte if byte < 0x20 or byte == 0x5C else bytes([byte]) for byte in text)


def tables_of_contents(path: Path) -> dict[str, list[tuple[bytes, bytes]] | None]:
    """Each table of contents the book has, "nav" and "ncx", as its entries; None for a file with no table in it.

    An entry is a pair: the line that bn-epub prints for it, and the line
    that goes into the checksum, which holds the label and the place as
    they are rather than as bn-epub prints them.
    """
    with zipfile.ZipFile(path) as archive:
        # The first entry of each name in any case of ASCII letters, as the package reader finds a book's files,
        # with the names read as UTF-8 whatever the ZIP file states about them.
        names = first_entries(archive)
        container = ET.fromstring(archive.read(names[folded("META-INF/container.xml")]))
        package_path = next(e.get("full-path") for e in container.iter() if local(e.tag) == "rootfile")
        package = parsed(archive.read(names[folded(package_path)]))
        base = posixpath.dirname(package_path).encode()
        items = [e for e in package.iter() if local(e.tag) == "item" and resolved(base, e.get("href") or "")]
        by_id: dict[str, ET.Element] = {}
        for item in items:
            if item.get("id"):
                by_id.setdefault(item.get("id"), item)

        def where(item: ET.Element) -> bytes:
            return resolved(base, item.get("href"))

        spine_element = next(e for e in package if local(e.tag) == "spine")
        spine = [folded(where(by_id[e.get("idref")])) for e in spine_element
                 if local(e.tag) == "itemref" and e.get("idref") in by_id]
        nav = next((e for e in items if "nav" in (e.get("properties") or "").split()), None)
        ncx = by_id.get(spine_element.get("toc")) if spine_element.get("toc") else None
        if ncx is None:
            ncx = next((e for e in items if kind_of_file(e) == "ncx"), None)

        tables: dict[str, list[tuple[bytes, bytes]] | None] = {}
        for kind, item in (("nav", nav), ("ncx", ncx)):
            if item is None or folded(where(item)) not in names:
                continue
            own = where(item)
            folder = own.rsplit(b"/", 1)[0] if b"/" in own else b""
            root = parsed(archive.read(names[folded(own)]))
            entries: list[tuple[bytes, bytes]] = []

            def entry(depth: int, text: ET.Element, reference: str | None) -> None:
                document = fragment = None
                if reference is not None:
                    file = resolved(folder, reference)
                    if file is None and reference.startswith("#"):
                        file = own
                    if file is not None and folded(file) in spine:
                        document = spine.index(folded(file))
                        if "#" in reference:
                            place = unquote_to_bytes(reference.split("#", 1)[1])
                            fragment = place if 0 < len(place) <= MAX_FRAGMENT else None
                start = b"%d\t%s\t" % (depth, str(document).encode() if document is not None else b"-")
                label = label_of(text)
                entries.append((start + (printable(fragment) if fragment else b"-") + b"\t" + printable(label),
                                start + (fragment or b"-") + b"\t" + label))

            if kind == "ncx":
                maps = [e for e in root.iter() if local(e.tag) == "navMap"]
                if not maps:
                    tables[kind] = None
                    continue

                def points(element: ET.Element):
                    for child in element:
                        if local(child.tag) == "navPoint":
                            yield child
                        else:
                            yield from points(child)

                def before_the_first_point(element: ET.Element):
                    """What a navPoint holds ahead of the first navPoint inside it. Returns False once it reaches one."""
                    for child in element:
                        if local(child.tag) == "navPoint":
                            return False
                        yield child
                        if (yield from before_the_first_point(child)) is False:
                            return False
                    return True

                def walk(element: ET.Element, depth: int) -> None:
                    for point in points(element):
                        text = source = None
                        for inner in before_the_first_point(point):
                            if text is None and local(inner.tag) == "text":
                                text = inner
                            if source is None and local(inner.tag) == "content" and inner.get("src") is not None:
                                source = inner.get("src")
                        entry(depth, text if text is not None else ET.Element("none"), source)
                        walk(point, depth + 1)

                walk(maps[0], 0)
            else:
                lists = [e for e in root.iter() if local(e.tag) == "nav"
                         and any(local(name) == "type" and "toc" in SPACE.split(value) for name, value in e.attrib.items())]
                if not lists:
                    tables[kind] = None
                    continue
                has_entry: dict[int, bool] = {}

                def walk(element: ET.Element, depth: int) -> None:
                    for child in element:
                        name = local(child.tag)
                        if name in ("ol", "ul"):
                            walk(child, depth + 1)
                        elif depth == 0:
                            walk(child, depth)
                        elif name == "li":
                            has_entry[depth] = False
                            walk(child, depth)
                        elif name == "a":
                            entry(depth - 1, child, child.get("href"))
                            has_entry[depth] = True
                        elif name == "span" and not has_entry.get(depth):
                            # A heading with no link of its own, which uses the first link inside it if there is one.
                            inner = next((e.get("href") for e in child.iter()
                                          if e is not child and local(e.tag) == "a" and e.get("href") is not None), None)
                            entry(depth - 1, child, inner)
                            has_entry[depth] = True
                        else:
                            walk(child, depth)

                walk(lists[0], 0)
            tables[kind] = entries
        return tables


def check_zip(tool: str, path: Path, figures: dict[str, int]) -> list[str]:
    try:
        figures["entries"] = zip_tool.compare(tool, path, cat_limit=2)
    except Failure as failure:
        return [f"bn-zip: {failure}"]
    return []


def check_xml(tool: str, path: Path, figures: dict[str, int]) -> list[str]:
    result = run(tool, "book", str(path))
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    if not lines:
        return [f"bn-xml: exited with {result.returncode} and printed nothing: {result.stderr[-120:]!r}"]
    said = {}
    for line in lines[:-1]:
        how, crc, count, _memory, _line, name = line.split(None, 5)
        said[name] = (how, int(crc, 16), int(count))
    problems = []
    everything: list[str] = []
    failed = 0
    with zipfile.ZipFile(path) as archive:
        wanted = [info for info in archive.infolist() if info.filename.lower().endswith(XML_SUFFIXES)]
        named = {info.filename: zip_tool.name_bytes(info).decode("utf-8", "replace") for info in wanted}
        if set(said) != set(named.values()) or len(said) != len(wanted):
            return [f"bn-xml: the {len(said)} documents it parsed are not the {len(wanted)} that Python finds by their "
                    "names"]
        for info in wanted:
            well_formed, expected = reference.xml_events.expat_events(archive.read(info))
            everything += expected
            how, crc, count = said[named[info.filename]]
            if not well_formed:
                failed += 1
                if how == "ok":
                    problems.append(f"bn-xml: {info.filename}: the tool accepts it as XML, and Python's expat rejects it")
            elif (how, crc, count) != ("ok", reference.xml_events.checksum(expected), len(expected)):
                problems.append(f"bn-xml: {info.filename}: {how}, {count} events, checksum {crc:08x}; Python's expat has "
                                f"{len(expected)} events, checksum {reference.xml_events.checksum(expected):08x}")
    if not failed and not lines[-1].startswith(f"{len(wanted)} documents, 0 failed; {len(everything)} events, "
                                               f"checksum of all {reference.xml_events.checksum(everything):08x}; "):
        problems.append(f"bn-xml: the last line is {lines[-1]!r}")
    figures["documents"] = len(wanted)
    figures["events"] = len(everything)
    figures["not_xml"] = failed
    return problems[:4]


def check_package(tool: str, path: Path, figures: dict[str, int]) -> list[str]:
    try:
        expected = package_lines(path)
    except Exception as error:  # Whatever a book can do to a parser.
        return [f"bn-epub info: Python could not read the package: {error!r}"]
    result = run(tool, "info", str(path))
    if result.returncode != 0:
        return [f"bn-epub info: exited with {result.returncode}: {result.stderr[-120:]!r}"]
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    if len(lines) < 2 or not lines[-2].startswith("memory: ") or not lines[-1].startswith("cost: "):
        return [f"bn-epub info: the last two lines are {lines[-2:]!r}"]
    got = lines[:-2]
    for number, (mine, theirs) in enumerate(zip(got, expected)):
        if mine != theirs:
            return [f"bn-epub info: line {number + 1} is {mine[:100]!r}, a reading by Python has {theirs[:100]!r}"]
    if len(got) != len(expected):
        return [f"bn-epub info: {len(got)} lines, a reading by Python has {len(expected)}"]
    figures["spine"] = int(next(line for line in got if line.startswith("spine: ")).split()[1])
    return []


def check_tables(tool: str, path: Path, figures: dict[str, int]) -> list[str]:
    try:
        tables = tables_of_contents(path)
    except Exception as error:  # Whatever a book can do to a parser.
        return [f"bn-epub toc: Python could not read the tables of contents: {error!r}"]
    problems = []
    read_by = "nav" if "nav" in tables else "ncx" if "ncx" in tables else None
    for option, kind in ((None, read_by), ("--nav", "nav"), ("--ncx", "ncx")):
        what = f"bn-epub toc {option or ''}".rstrip()
        result = run(tool, "toc", str(path), *([option] if option else []))
        if kind is None or kind not in tables:
            if result.returncode != 1 or b"no table of contents" not in result.stderr:
                problems.append(f"{what}: the book has none, and it exited with {result.returncode}: "
                                f"{result.stderr[-80:]!r}")
            continue
        entries = tables[kind]
        if entries is None:
            if result.returncode != 1 or b"not a table of contents" not in result.stderr:
                problems.append(f"{what}: Python finds no table in the file, and it exited with {result.returncode}: "
                                f"{result.stderr[-80:]!r}")
            continue
        if result.returncode != 0:
            problems.append(f"{what}: exited with {result.returncode}: {result.stderr[-120:]!r}")
            continue
        checksum = zlib.crc32(b"".join(summed + b"\n" for _, summed in entries))
        expected = [b"toc: " + kind.encode(), *(line for line, _ in entries), b"entries: %d" % len(entries),
                    b"checksum: %08x" % checksum]
        got = result.stdout.split(b"\n")
        different = next((number for number, (mine, theirs) in enumerate(zip(got, expected)) if mine != theirs), None)
        if different is not None:
            problems.append(f"{what}: line {different + 1} is {got[different][:100]!r}, a reading by Python has "
                            f"{expected[different][:100]!r}")
        elif len(got) <= len(expected) or not got[len(expected)].startswith(b"cost: "):
            problems.append(f"{what}: after the entries, it printed {got[len(expected):len(expected) + 1]!r}")
        else:
            figures["tables"] = figures.get("tables", 0) + 1
            figures["toc_entries"] = figures.get("toc_entries", 0) + len(entries)
    return problems


KNOWN_FAMILIES: dict[str, list] = {}


def known_families(tool: str) -> list:
    """The names of faces that `bn-css` knows, which the script asks it for once."""
    if tool not in KNOWN_FAMILIES:
        KNOWN_FAMILIES[tool] = reference.css.known_families(tool)
    return KNOWN_FAMILIES[tool]


def check_css(tool: str, path: Path, figures: dict) -> list[str]:
    result = run(tool, "book", str(path), "--dropped")
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    # After the summary come the skipped items and the families that nothing classed, one to a line.
    unclassed = {}
    while lines and lines[-1].startswith(("dropped ", "unclassed ")):
        last = lines.pop()
        if last.startswith("unclassed "):
            _, count, _, names = last.split(" ", 3)
            unclassed[names] = int(count)
    if len(lines) < 3 or not lines[-3].startswith("css_families=") or not lines[-2].startswith("css_sheets=") or \
            not lines[-1].startswith("css_table_bytes="):
        return [f"bn-css: exited with {result.returncode} and its last lines are {lines[-3:]!r}: {result.stderr[-120:]!r}"]
    table = {key: int(value) for key, value in (item.split("=") for item in lines[-1].split())}
    families = {key: int(value) for key, value in (item.split("=") for item in lines[-3].split())}
    faces: list[str] = []
    said = {}
    for line in lines[:-3]:
        how, crc, rules, declarations, dropped, name = line.split(None, 5)
        said[name] = (how, crc, int(rules), int(declarations), int(dropped))
    problems = []
    all_rules = all_declarations = all_dropped = 0
    with zipfile.ZipFile(path) as archive:
        wanted = [info for info in archive.infolist() if info.filename.lower().endswith(".css")]
        named = {info.filename: zip_tool.name_bytes(info).decode("utf-8", "replace") for info in wanted}
        if set(said) != set(named.values()) or len(said) != len(wanted):
            return [f"bn-css: the {len(said)} sheets it read are not the {len(wanted)} that Python finds by their names"]
        for info in wanted:
            expected = reference.css.read_css(archive.read(info), faces=faces)
            rules = sum(1 for line in expected if line == b"}")
            declarations = sum(1 for line in expected if line.startswith(b"D "))
            dropped = sum(1 for line in expected if line.startswith(b"X "))
            mine = ("ok", f"{reference.css.checksum(expected):08x}", rules, declarations, dropped)
            if said[named[info.filename]] != mine:
                problems.append(f"bn-css: {info.filename}: {said[named[info.filename]]}; the second reading has {mine}")
            all_rules += rules
            all_declarations += declarations
            all_dropped += dropped
            # What the reading skipped, for the report: by kind, and for the
            # kinds whose text is a name, by name. A book counts once for each.
            seen = set()
            for line in expected:
                if not line.startswith(b"X "):
                    continue
                kind, _, text = line[2:].decode("utf-8", "replace").partition(": ")
                keys = [f"dropped\t{kind}"]
                if kind in ("property", "pseudo-class", "pseudo-element", "at-rule", "media block"):
                    keys.append(f"dropped\t{kind}\t{text.lower()}")
                for key in keys:
                    figures[key] = figures.get(key, 0) + 1
                    seen.add(key)
            for key in seen:
                figures["books " + key] = 1
    # The family class of each font-family value, by the second computation.
    mine = {key: 0 for key in families}
    mine_unclassed: dict[str, int] = {}
    known = known_families(tool)
    for written in faces:
        kind, how = reference.css.class_of_families(written, known)
        mine["css_families"] += 1
        mine["css_families_" + kind] += 1
        mine["css_families_" + {"keyword": "keyword", "name": "name", "-": "unclassed"}[how]] += 1
        if how == "-":
            names = reference.css.families(written).translate(reference.css.ESCAPES)
            names = names.encode("latin-1").decode("utf-8", "replace")
            mine_unclassed[names] = mine_unclassed.get(names, 0) + 1
    if families != mine or unclassed != mine_unclassed:
        problems.append(f"bn-css: the family classes of its font-family values: {families}, unclassified "
                        f"{sorted(unclassed.items())[:3]}; the second computation has {mine}, "
                        f"{sorted(mine_unclassed.items())[:3]}")
    for key, count in families.items():
        figures[key] = count
    if families["css_families"]:
        figures["books css_families"] = 1
    if families["css_families_unclassed"]:
        figures["books css_families_unclassed"] = 1
    for names, count in unclassed.items():
        figures[f"unclassed\t{names}"] = count
        figures[f"books unclassed\t{names}"] = 1
    figures["sheets"] = len(wanted)
    figures["css_rules"] = all_rules
    figures["css_declarations"] = all_declarations
    figures["css_dropped"] = all_dropped
    # The size of a table of all the book's rules, kept book by book for the
    # report.
    if wanted:
        figures["table bytes"] = [table["css_table_bytes"]]
        figures["table rules"] = [table["css_table_rules"]]
        figures["table nodes"] = [table["css_table_nodes"]]
    figures["table_left_out"] = table["css_table_left_out"] + table["css_table_sheets_left_out"]
    return problems[:4]


def elements_of(document: bytes) -> int | None:
    """How many elements a document has; None if it is not XML."""
    elements = 0

    def start(name: str, attributes: dict[str, str]) -> None:
        nonlocal elements
        elements += 1

    parser = xml.parsers.expat.ParserCreate()
    parser.StartElementHandler = start
    try:
        parser.Parse(document, True)
    except xml.parsers.expat.ExpatError:
        return None
    return elements


def check_sheets(tool: str, path: Path, figures: dict) -> list[str]:
    """The sheets each document asks for: what `bn-css sheets` finds, compared with the second implementation."""
    said = sheets_tool.said_by(tool, path)
    if isinstance(said, str):
        return [f"bn-css sheets: {said}"]
    lists, left, took = said
    problems = []
    with zipfile.ZipFile(path) as archive:
        by_name = {zip_tool.name_bytes(info): info for info in archive.infolist()}
        if len({folded(name) for name in by_name}) != len(archive.infolist()):
            # Two entries with one name, in some case of its ASCII letters: this check cannot determine which one
            # the tool should find.
            return []
        documents = [name for name in by_name if name.lower().endswith((b".xhtml", b".html", b".htm"))]
        if list(lists) != documents:
            return [f"bn-css sheets: the {len(lists)} documents it processed are not the {len(documents)} that Python "
                    "finds by their names"]
        figures["asked documents"] = len(documents)
        figures["asked sheets"] = took["sheets_given"]
        figures["sheets read"] = [took["sheets_read"]]
        figures["sheets names"] = [took["sheets_names_bytes"]]
        for kind, count in left.items():
            figures[f"left out\t{kind}"] = count
            figures[f"books left out\t{kind}"] = 1
        # Where the tool ran out of room, or a file is damaged, its result
        # differs from the second implementation's, which does not handle
        # those cases.
        if any(left[kind] for kind in reference.sheets.NOT_WORKED_OUT):
            figures["sheets_not_compared"] = 1
            return []
        book = reference.sheets.Book(by_name, lambda name: archive.read(by_name[name]))
        expected_left: Counter = Counter()
        most_links = 0
        for name in documents:
            listed, document_left, own = book.sheets_of(name)
            expected_left += document_left
            most_links = max(most_links, len(listed))
            if own:
                figures["own styles"] = figures.get("own styles", 0) + 1
                figures["own style bytes"] = figures.get("own style bytes", []) + [sum(len(text) + 1 for text in own)]
            if lists[name] != listed and len(problems) < 4:
                problems.append(f"bn-css sheets: {name!r} receives {lists[name]}; the second implementation finds {listed}")
        figures["most sheets"] = [most_links]
        if left != expected_left:
            problems.append(f"bn-css sheets: left out, by kind: {dict(left)}; the second implementation has "
                            f"{dict(expected_left)}")
        problems += check_spine_sheets(tool, path, archive, by_name, figures)
    return problems[:4]


def check_spine_sheets(tool: str, path: Path, archive: zipfile.ZipFile, by_name: dict, figures: dict) -> list[str]:
    """The sheets of the documents of the spine, in reading order: `bn-css sheets --spine`, which opens each
    document from where the package says it is, as a reader goes through a book, compared with the second
    implementation by the checksum of the sheets every document receives. And what finding them costs in reads of
    the file: that way, and with each document found in the ZIP file by its name."""
    if "spine" not in figures:
        return []  # A package that could not be read: check_package has reported it.
    lines = package_lines(path)
    spine = [line.split(" ", 2)[2] for line in lines[9:9 + int(lines[8].split()[1])]]
    entries: dict[str, zipfile.ZipInfo] = {}
    for info in archive.infolist():
        entries.setdefault(entry_name(info), info)
    said = sheets_tool.said_by(tool, path, "--spine")
    if isinstance(said, str):
        return [f"bn-css sheets --spine: {said}"]
    _, left, took = said
    figures["spine asked documents"] = took["sheets_documents"]
    figures["spine reads by place"] = took["sheets_reads"]
    figures["most spine reads by place"] = [took["sheets_reads"]]
    problems = []
    by_their_names = sheets_tool.said_by(tool, path, "--spine", "--by-name")
    if isinstance(by_their_names, str):
        problems.append(f"bn-css sheets --spine --by-name: {by_their_names}")
    else:
        figures["spine reads by name"] = by_their_names[2]["sheets_reads"]
        figures["most spine reads by name"] = [by_their_names[2]["sheets_reads"]]
        if by_their_names[2]["sheets_checksum"] != took["sheets_checksum"]:
            problems.append("bn-css sheets --spine: the documents found by their names receive other sheets than "
                            "the same documents opened from their places")
    # Skip what the second implementation does not handle, as for the
    # documents by their names. Skip a spine with a document that the tool
    # could not open too: the tool reports nothing about that document.
    if any(left[kind] for kind in reference.sheets.NOT_WORKED_OUT) or took["sheets_unopened"]:
        figures["spine_not_compared"] = 1
        return problems
    book = reference.sheets.Book(by_name, lambda name: archive.read(by_name[name]))
    found = []
    absent = 0
    for name in spine:
        if name not in entries:
            absent += 1
            continue
        key = zip_tool.name_bytes(entries[name])
        listed, document_left, _ = book.sheets_of(key)
        found.append((key, listed, document_left))
    if (took["sheets_documents"], took["sheets_absent"]) != (len(found), absent):
        problems.append(f"bn-css sheets --spine: it processed {took['sheets_documents']} documents and found "
                        f"{took['sheets_absent']} missing; Python has {len(found)} and {absent}")
    elif took["sheets_checksum"] != reference.sheets.digest_of(found):
        problems.append(f"bn-css sheets --spine: the sheets that the spine's documents receive have the checksum "
                        f"{took['sheets_checksum']:08x}; the second implementation computes "
                        f"{reference.sheets.digest_of(found):08x}")
    return problems


def check_cascade(tool: str, path: Path, figures: dict) -> list[str]:
    """What the rules assign the elements of a few documents: `bn-css document`, which finds each document's
    sheets itself, compared with the second computation of the cascade, given the sheets that the second
    implementation finds."""
    problems = []
    with zipfile.ZipFile(path) as archive:
        by_name = {zip_tool.name_bytes(info): info for info in archive.infolist()}
        if len({folded(name) for name in by_name}) != len(archive.infolist()):
            # Two entries with one name, in some case of its ASCII letters: this check cannot determine which one
            # the tool should find.
            return []
        documents = [(name, info) for name, info in by_name.items() if name.lower().endswith((b".xhtml", b".html", b".htm"))]
        book = reference.sheets.Book(by_name, lambda name: archive.read(by_name[name]))
        left = MAX_CASCADE_ELEMENTS
        done = 0
        for name, info in documents[:MAX_CASCADE_LOOKED_AT]:
            if done == MAX_CASCADE_DOCUMENTS:
                break
            document = archive.read(info)
            elements = elements_of(document)
            if elements is None or elements > left:
                continue

            # The sheets the document receives, by the second implementation:
            # those it links, each after the sheets it imports, and then its
            # own.
            listed, _, own = book.sheets_of(name)
            sheets = [book.contents(sheet) for sheet in listed if sheet != reference.sheets.OWN_STYLE] + own

            result = run(tool, "document", "--sum", str(path), name)
            said = result.stdout.decode("utf-8", "replace").split()
            if result.returncode != 0 or len(said) < 4 or said[0] != "document":
                problems.append(f"bn-css document: {name!r}: exited with {result.returncode}: {result.stderr[-120:]!r}")
                continue
            took = {key: int(value) for key, value in (item.split("=") for item in said[2:])}
            if took["left_out"] or took["too_deep"] or took["too_many_tests"]:
                figures["cascade_not_compared"] = figures.get("cascade_not_compared", 0) + 1
                continue
            expected, counted = reference.css_cascade.cascade_lines(sheets, document, known_families(tool))
            mine = (said[1], took["elements"], took["lines"])
            theirs = (f"{reference.css.checksum(expected):08x}", counted, len(expected))
            if mine != theirs:
                # Find where they differ from the lines themselves: the
                # elements' lines come after the lines for the sheets.
                got = [line for line in run(tool, "document", str(path), name).stdout.split(b"\n")[:-1]
                       if line[:2] not in (b"S ", b"X ")]
                at = next((i for i, (a, b) in enumerate(zip(got, expected)) if a != b), min(len(got), len(expected)))
                problems.append(f"bn-css document: {name!r} with {len(sheets)} sheets: {mine}; the second computation "
                                f"has {theirs}; line {at + 1} is {got[at:at + 1]!r}, and the second computation's is "
                                f"{expected[at:at + 1]!r}")
                continue
            done += 1
            left -= elements
            figures["cascade_documents"] = figures.get("cascade_documents", 0) + 1
            figures["cascade_elements"] = figures.get("cascade_elements", 0) + elements
            figures["cascade_set"] = figures.get("cascade_set", 0) + len(expected) - (2 * elements)
            figures["cascade_too_many_classes"] = figures.get("cascade_too_many_classes", 0) + took["too_many_classes"]
            figures["level bytes"] = [max(figures.get("level bytes", [0])[0], took["level_bytes"])]
            figures["most work"] = [max(figures.get("most work", [0])[0], took["most_work"])]

            # The style each element then has, by the style stack and by the second computation of it.
            result = run(tool, "document", "--styles", "--sum", str(path), name)
            said = result.stdout.decode("utf-8", "replace").split()
            if result.returncode != 0 or len(said) < 4 or said[0] != "styles":
                problems.append(f"bn-css document --styles: {name!r}: exited with {result.returncode}: "
                                f"{result.stderr[-120:]!r}")
                continue
            took = {key: int(value) for key, value in (item.split("=") for item in said[2:])}
            expected, counted, left_out, languages = reference.styles.styles_lines(sheets, document,
                                                                                   known_families(tool))
            theirs = dict(left_out, languages=languages, elements=counted, lines=len(expected))
            mine = {key: took.get(key) for key in theirs}
            if said[1] != f"{reference.css.checksum(expected):08x}" or mine != theirs:
                got = [line for line in run(tool, "document", "--styles", str(path), name).stdout.split(b"\n")[:-1]
                       if line[:2] not in (b"S ", b"X ")]
                at = next((i for i, (a, b) in enumerate(zip(got, expected)) if a != b), min(len(got), len(expected)))
                problems.append(f"bn-css document --styles: {name!r}: {said[1]} {mine}; the second computation has "
                                f"{reference.css.checksum(expected):08x} {theirs}; line {at + 1} is "
                                f"{got[at:at + 1]!r}, and the second computation's is {expected[at:at + 1]!r}")
                continue
            figures["styles_documents"] = figures.get("styles_documents", 0) + 1
            figures["styles_elements"] = figures.get("styles_elements", 0) + counted
            figures["styles_lines"] = figures.get("styles_lines", 0) + len(expected) - (2 * counted)
            figures["most languages"] = [max(figures.get("most languages", [0])[0], languages)]
            for kind, count in left_out.items():
                if count:
                    figures[f"styles left out\t{kind}"] = figures.get(f"styles left out\t{kind}", 0) + count
                    figures[f"books styles left out\t{kind}"] = 1

            # The blocks the document produces, by the tool and by the second computation, which the script
            # compares only where the document goes no deeper than the tool keeps.
            if left_out["styles_too_deep"]:
                figures["blocks_not_compared"] = figures.get("blocks_not_compared", 0) + 1
                continue
            result = run(tool, "document", "--blocks", "--sum", str(path), name)
            said = result.stdout.decode("utf-8", "replace").split()
            if result.returncode != 0 or len(said) < 4 or said[0] != "blocks":
                problems.append(f"bn-css document --blocks: {name!r}: exited with {result.returncode}: "
                                f"{result.stderr[-120:]!r}")
                continue
            took = {key: int(value) for key, value in (item.split("=") for item in said[2:])}
            expected, counted, counts, left_out, languages = reference.blocks.blocks_lines(sheets, document,
                                                                                     known_families(tool))
            theirs = dict(counts, **left_out, languages=languages, elements=counted, lines=len(expected), work_over=0)
            mine = {key: took.get(key) for key in theirs}
            if said[1] != f"{reference.css.checksum(expected):08x}" or mine != theirs:
                got = [line for line in run(tool, "document", "--blocks", str(path), name).stdout.split(b"\n")[:-1]
                       if line[:2] != b"X "]
                at = next((i for i, (a, b) in enumerate(zip(got, expected)) if a != b), min(len(got), len(expected)))
                differ = {key: (mine[key], theirs[key]) for key in theirs if mine[key] != theirs[key]}
                problems.append(f"bn-css document --blocks: {name!r}: {said[1]}; the second computation has "
                                f"{reference.css.checksum(expected):08x}; they differ in {differ}; line {at + 1} "
                                f"is {got[at:at + 1]!r}, and the second computation's is {expected[at:at + 1]!r}, "
                                f"after {got[max(0, at - 4):at]!r}")
                continue
            figures["blocks_documents"] = figures.get("blocks_documents", 0) + 1
            figures["blocks most work"] = [max(figures.get("blocks most work", [0])[0], took["blocks_most_work"])]
            for kind, count in counts.items():
                figures[f"blocks counted\t{kind}"] = figures.get(f"blocks counted\t{kind}", 0) + count
                if count:
                    figures[f"books blocks counted\t{kind}"] = 1
    return problems[:4]


def check_png(tool: str, path: Path, figures: dict) -> list[str]:
    result = run(tool, "book", str(path))
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    if not lines or not lines[-1].startswith("png_files="):
        return [f"bn-png: exited with {result.returncode} and its last line is {lines[-1:]!r}: {result.stderr[-120:]!r}"]
    said = {}
    for line in lines[:-1]:
        if line.startswith("unreadable "):
            said[line[len("unreadable "):]] = "unreadable"
        else:
            fields = line.split(" ", 10)
            said[fields[10]] = " ".join(fields[:10])
    problems = []
    pictures = 0
    pixels = 0
    most_room = 0
    with zipfile.ZipFile(path) as archive:
        wanted = [info for info in archive.infolist() if info.filename.lower().endswith(".png")]
        named = {info.filename: zip_tool.name_bytes(info).decode("utf-8", "replace") for info in wanted}
        if set(said) != set(named.values()) or len(said) != len(wanted):
            return [f"bn-png: the {len(said)} pictures it read are not the {len(wanted)} that Python finds by their "
                    "names"]
        for info in wanted:
            expected = reference.png.read_png(archive.read(info))
            theirs = said[named[info.filename]]
            if expected.exact and theirs != expected.line():
                problems.append(f"bn-png: {info.filename}: {theirs}; the second reading has {expected.line()}")
            elif not expected.exact and (theirs.split(" ", 1)[0] == "ok" and expected.status != "ok" or
                                         not expected.agrees_with_chunk_failure(theirs)):
                problems.append(f"bn-png: {info.filename}: {theirs}; the second reading has {expected.line()}")
            pictures += 1
            if expected.header:
                pixels += expected.header[0] * expected.header[1]
                most_room = max(most_room, expected.room)
            if expected.status != "ok":
                figures[f"png {expected.status}"] = figures.get(f"png {expected.status}", 0) + 1
    figures["pngs"] = pictures
    figures["png_pixels"] = pixels
    if pictures:
        figures["png room"] = [most_room]
    return problems[:4]


def check_gif(tool: str, path: Path, figures: dict) -> list[str]:
    result = run(tool, "book", str(path))
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    if not lines or not lines[-1].startswith("gif_files="):
        return [f"bn-gif: exited with {result.returncode} and its last line is {lines[-1:]!r}: {result.stderr[-120:]!r}"]
    said = {}
    for line in lines[:-1]:
        if line.startswith("unreadable "):
            said[line[len("unreadable "):]] = "unreadable"
        else:
            fields = line.split(" ", 9)
            said[fields[9]] = " ".join(fields[:9])
    problems = []
    pictures = 0
    pixels = 0
    most_room = 0
    with zipfile.ZipFile(path) as archive:
        wanted = [info for info in archive.infolist() if info.filename.lower().endswith(".gif")]
        named = {info.filename: zip_tool.name_bytes(info).decode("utf-8", "replace") for info in wanted}
        if set(said) != set(named.values()) or len(said) != len(wanted):
            return [f"bn-gif: the {len(said)} pictures it read are not the {len(wanted)} that Python finds by their "
                    "names"]
        for info in wanted:
            expected = reference.gif.read_gif(archive.read(info))
            theirs = said[named[info.filename]]
            if theirs != expected.line():
                problems.append(f"bn-gif: {info.filename}: {theirs}; the second reading has {expected.line()}")
            pictures += 1
            if expected.header:
                pixels += expected.header[0] * expected.header[1]
                most_room = max(most_room, expected.room)
            if expected.status != "ok":
                figures[f"gif {expected.status}"] = figures.get(f"gif {expected.status}", 0) + 1
    figures["gifs"] = pictures
    figures["gif_pixels"] = pixels
    if pictures:
        figures["gif room"] = [most_room]
    return problems[:4]


def is_jpeg(name: str) -> bool:
    """Whether bn-jpeg book treats an entry as a picture: by the ending of its name, in either case."""
    lowered = name.lower()
    return any(len(name) > len(ending) and lowered.endswith(ending) for ending in (".jpg", ".jpeg"))


def check_jpeg(tool: str, path: Path, figures: dict) -> list[str]:
    result = run(tool, "book", str(path), "--reduce", "8")
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    if not lines or not lines[-1].startswith("jpeg_files="):
        return [f"bn-jpeg: exited with {result.returncode} and its last line is {lines[-1:]!r}: {result.stderr[-120:]!r}"]
    said = {}
    for line in lines[:-1]:
        if line.startswith("unreadable "):
            said[line[len("unreadable "):]] = "unreadable"
        else:
            # A progressive picture's line has how many scans the tool decoded and left out before the name.
            fields = line.split(" ", 14)
            count = 14 if len(fields) == 15 and fields[4].startswith("progressive") and fields[11] == "scans" else 11
            fields = line.split(" ", count)
            said[fields[count]] = " ".join(fields[:count])
    problems = []
    pictures = 0
    pixels = 0
    most_room = 0
    with zipfile.ZipFile(path) as archive:
        named = {info.filename: zip_tool.name_bytes(info).decode("utf-8", "replace") for info in archive.infolist()}
        wanted = [info for info in archive.infolist() if is_jpeg(named[info.filename])]
        if set(said) != {named[info.filename] for info in wanted} or len(said) != len(wanted):
            return [f"bn-jpeg: the {len(said)} pictures it read are not the {len(wanted)} that Python finds by their "
                    "names"]
        for info in wanted:
            expected = reference.jpeg.read_jpeg(archive.read(info), 8)
            theirs = said[named[info.filename]]
            if theirs != expected.line():
                problems.append(f"bn-jpeg: {info.filename}: {theirs}; the second reading has {expected.line()}")
            pictures += 1
            if expected.frame:
                pixels += expected.frame.width * expected.frame.height
                most_room = max(most_room, expected.frame.room(1, expected.every_scan))
            if expected.status != "ok":
                figures[f"jpeg {expected.status}"] = figures.get(f"jpeg {expected.status}", 0) + 1
    figures["jpegs"] = pictures
    figures["jpeg_pixels"] = pixels
    if pictures:
        figures["jpeg room"] = [most_room]
    return problems[:4]


class DocumentFigures(HTMLParser):
    """Counts the paragraphs and the ids of one document.

    A paragraph is what tools/layout-text.py takes as one: the text between
    the starts and ends of that script's block elements. This class also
    leaves out the text inside the elements that the script leaves out.
    """

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.pieces: list[str] = []
        self.left_out = 0  # The depth inside elements whose text is left out.
        self.paragraphs = 0
        self.largest = 0
        self.ids: set[str] = set()

    def end_paragraph(self) -> None:
        text = re.sub(" +", " ", "".join(self.pieces)).strip(" \n")
        self.pieces = []
        if text:
            self.paragraphs += 1
            self.largest = max(self.largest, len(text.encode("utf-8", "replace")))

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        given = dict(attrs)
        tag = tag.lower().split(":")[-1]
        name = given.get("id") or (given.get("name") if tag == "a" else None)
        if name:
            self.ids.add(name)
        if tag in layout_text.LEFT_OUT:
            self.left_out += 1
        elif tag in layout_text.BLOCKS:
            self.end_paragraph()
        elif tag == "br" and not self.left_out:
            self.pieces.append("\n")

    def handle_endtag(self, tag: str) -> None:
        tag = tag.lower().split(":")[-1]
        if tag in layout_text.LEFT_OUT:
            self.left_out = max(0, self.left_out - 1)
        elif tag in layout_text.BLOCKS:
            self.end_paragraph()

    def handle_data(self, data: str) -> None:
        if not self.left_out:
            self.pieces.append(layout_text.SPACE.sub(" ", data))

    def close(self) -> None:
        super().close()
        self.end_paragraph()


def count_documents(path: Path, figures: dict) -> None:
    """What the documents of the book's spine hold: their paragraphs and their ids. This function compares
    nothing with a tool, since no tool reads a document's text yet; it counts them so that the figures are
    available."""
    try:
        lines = package_lines(path)
    except Exception:  # Whatever a book can do to a parser: check_package has reported it.
        return
    # The package's reading has a line for each item of the spine after the
    # line that counts them: whether the item is linear, the kind that its
    # media type makes it, and its name, or ? for a file the book lacks.
    spine = [line.split(" ", 2) for line in lines[9:9 + int(lines[8].split()[1])]]
    most: dict[str, tuple[int, str]] = {}
    read = set()
    with zipfile.ZipFile(path) as archive:
        entries: dict[str, zipfile.ZipInfo] = {}
        for info in archive.infolist():
            entries.setdefault(entry_name(info), info)
        for _, kind, name in spine:
            if name not in entries:
                figures["spine not there"] = figures.get("spine not there", 0) + 1
                continue
            if name in read:
                continue
            read.add(name)
            if kind != "xhtml":
                figures[f"spine of kind\t{kind}"] = figures.get(f"spine of kind\t{kind}", 0) + 1
                continue
            data = archive.read(entries[name])
            counted = DocumentFigures()
            try:
                counted.feed(data.decode("utf-16" if data[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8", "replace"))
                counted.close()
            except Exception:  # Python's HTML parser gives up on a few things a document can hold.
                figures["documents given up"] = figures.get("documents given up", 0) + 1
                continue
            names = [len(given.encode("utf-8", "replace")) for given in counted.ids]
            for key, value in (("bytes", len(data)), ("paragraphs", counted.paragraphs), ("largest", counted.largest),
                               ("ids", len(names)), ("id bytes", sum(names)), ("longest id", max(names, default=0))):
                figures.setdefault(f"document {key}", []).append(value)
                if key not in most or value > most[key][0]:
                    most[key] = (value, name)
    # For each book, the largest value of each figure among its documents, and which document has it.
    for key, (value, name) in most.items():
        figures[f"most {key}"] = [(value, path.name, name)]


# The mistakes that the importer's parser does not repair (docs/xml.md, Repairs), by expat's numbers for them.
NOT_REPAIRED = {xml.parsers.expat.errors.codes[message] for message in (
    xml.parsers.expat.errors.XML_ERROR_DUPLICATE_ATTRIBUTE, xml.parsers.expat.errors.XML_ERROR_UNKNOWN_ENCODING,
    xml.parsers.expat.errors.XML_ERROR_INCORRECT_ENCODING)}


def first_mistake(document: bytes) -> int:
    """The number by which Python's expat names the first mistake in a document that is not XML."""
    parser = xml.parsers.expat.ParserCreate()
    try:
        parser.Parse(document, True)
    except xml.parsers.expat.ExpatError as error:
        return error.code
    return 0


def expected_chapters(path: Path) -> list[tuple[str, tuple[str, ...], str]]:
    """How each item of the book's spine should end as a chapter, by Python's reading of the book: the state, the
    reasons the importer may give, and the document's name."""
    lines = package_lines(path)
    # The package's reading has a line for each item of the spine after the
    # line that counts them, as count_documents() describes.
    spine = [line.split(" ", 2) for line in lines[9:9 + int(lines[8].split()[1])]]
    expected = []
    read: dict[str, tuple[str, tuple[str, ...]]] = {}
    with zipfile.ZipFile(path) as archive:
        entries: dict[str, zipfile.ZipInfo] = {}
        for info in archive.infolist():
            entries.setdefault(entry_name(info), info)
        for _, kind, name in spine:
            if name not in entries:
                expected.append(("refused", ("no-file",), name))
            elif kind != "xhtml":
                expected.append(("no-document", ("none",), name))
            else:
                if name not in read:
                    try:
                        document = archive.read(entries[name])
                        whole = reference.xml_events.expat_events(document)[0]
                        # The importer's parser repairs the mistakes that books commonly make
                        # (docs/xml.md, Repairs), which Python's reading does not, unless the first is one
                        # that it does not repair.
                        if whole:
                            read[name] = ("whole", ("none",))
                        elif first_mistake(document) in NOT_REPAIRED:
                            read[name] = ("cut-short or refused", ("not-XML",))
                        else:
                            read[name] = ("repaired or cut-short or refused", ("none", "not-XML"))
                    except Exception:  # The entry cannot be read out of the ZIP file.
                        read[name] = ("cut-short or refused", ("unreadable", "no-file"))
                expected.append((*read[name], name))
    return expected


def pictures_in(document: bytes, base: bytes, numbers: dict[bytes, int]) -> list[int]:
    """The pictures of a document, in document order, by Python's expat: each `img` by its `src` and each `image`
    by its `href` with or without a prefix, as the number among the book's pictures of the file that its address
    points to, in any case of ASCII letters (`numbers` is keyed by folded())."""
    found: list[int] = []

    def start(name: str, attributes: list[str]) -> None:
        pairs = list(zip(attributes[::2], attributes[1::2]))
        source = None
        if reference.css.lower(name) == "img":
            source = next((value for key, value in pairs if key == "src"), "")
        elif reference.css.lower(name.rpartition(":")[2]) == "image":
            source = next((value for key, value in pairs if key == "href"), None)
            if source is None:
                source = next((value for key, value in pairs if key.rpartition(":")[2] == "href"), "")
        if source is not None:
            file = reference.sheets.resolved(base, source)
            found.append(numbers.get(folded(file), NO_PICTURE) if file is not None else NO_PICTURE)

    parser = xml.parsers.expat.ParserCreate()
    parser.ordered_attributes = True
    parser.StartElementHandler = start
    try:
        parser.Parse(document, True)
    except xml.parsers.expat.ExpatError:
        pass
    return found


def cells_in(document: bytes) -> list[tuple] | None:
    """The cells of a document's tables, in document order, by Python's expat and HTML's table layout, each as
    (table, row, column, rowspan, colspan, header, depth). Tables are numbered as they open, and a row group ends
    the rowspans before it. A cell's column is the first of its row that no rowspan from above holds. The function
    follows up to four tables inside one another and rowspans over up to 64 columns, and treats a cell inside a
    cell of its table as part of that cell. Every `td` and `th` is a cell here, whatever a sheet makes of it.
    Returns None if the document is not XML to its end."""
    found: list[tuple] = []
    tables: list[dict] = []
    open_names: list[str] = []
    untracked: list[int | None] = [None]
    begun = [0]

    def span(attributes: dict, name: str) -> int:
        text = attributes.get(name, "")
        if not reference.blocks.WHOLE_NUMBER.match(text) or int(text) < 1:
            return 1
        return min(int(text), 255)

    def start(name: str, attributes: dict) -> None:
        name = reference.css.lower(name)
        depth = len(open_names)
        open_names.append(name)
        if untracked[0] is not None:
            return
        if name == "table":
            if len(tables) == reference.blocks.MOST_OPEN_TABLES:
                untracked[0] = depth
                return
            tables.append({"number": min(begun[0], 65535), "rows": 0, "next": 0, "at": depth, "group": None,
                           "cell": None, "held": [0] * reference.blocks.MOST_TABLE_COLUMNS})
            begun[0] = min(begun[0] + 1, 65536)
            return
        if not tables:
            return
        table = tables[-1]
        if name in ("thead", "tbody", "tfoot"):
            table["held"] = [0] * reference.blocks.MOST_TABLE_COLUMNS
            table["group"] = depth
        elif name == "tr":
            table["rows"], table["next"] = min(table["rows"] + 1, 65536), 0
        elif name in ("td", "th") and table["cell"] is None:
            if table["rows"] == 0:
                table["rows"], table["next"] = 1, 0
            row = table["rows"] - 1
            column = table["next"]
            while column < reference.blocks.MOST_TABLE_COLUMNS and table["held"][column] > row:
                column += 1
            rows, columns = span(attributes, "rowspan"), span(attributes, "colspan")
            for at in range(column, min(column + columns, reference.blocks.MOST_TABLE_COLUMNS)):
                table["held"][at] = max(table["held"][at], min(row + rows, 65535))
            table["next"] = min(column + columns, 65536)
            table["cell"] = depth
            found.append((table["number"], min(row, 65535), min(column, 65535), rows, columns, int(name == "th"),
                          len(tables)))

    def end(_: str) -> None:
        depth = len(open_names) - 1
        open_names.pop()
        if untracked[0] is not None:
            if depth == untracked[0]:
                untracked[0] = None
            return
        if not tables:
            return
        table = tables[-1]
        if table["cell"] == depth:
            table["cell"] = None
        elif table["group"] == depth:
            table["held"] = [0] * reference.blocks.MOST_TABLE_COLUMNS
            table["group"] = None
        elif table["at"] == depth:
            tables.pop()

    parser = xml.parsers.expat.ParserCreate()
    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.UseForeignDTD(True)
    parser.SetParamEntityParsing(xml.parsers.expat.XML_PARAM_ENTITY_PARSING_NEVER)
    try:
        parser.Parse(document, True)
    except xml.parsers.expat.ExpatError:
        return None
    return found


def starts_problems(blocks: list[dict]) -> list[str]:
    """The problems with where a chapter's blocks in cells say their rows and tables begin, judged by the cells
    alone. Each block in a cell states where they begin, and no other block does. Along consecutive blocks in cells,
    each count either goes up by one or restarts at 0; a table that restarts also restarts the row, and a run's
    first block starts both. Two blocks of the outermost table in a run, with no table started between them, belong
    to one table, and to one row unless a row starts between them. A block of a table's first row states no column
    count, and a later block states how far the cells of the outermost table's first row reach, with spans
    counted."""
    problems: list[str] = []
    first_row = 0  # How far the cells of the table's first row reach so far.
    before = None  # The block before, if it is in a cell: its number and its two counts.
    outer = None  # The last block of the outermost table in the run: its table, its row and its two counts.
    for number, block in enumerate(blocks):
        cell = block["style"].get("table", ((0, 0, 0, 0, 0, 0, 0), False))[0]
        starts = block["style"].get("starts", (None, False))[0]
        if cell[6] == 0:
            if starts is not None:
                problems.append(f"block {number} is in no cell, and records where its row begins")
            before = outer = None
            continue
        if starts is None:
            problems.append(f"block {number} is in a cell, and does not record where its row begins")
            before = outer = None
            continue
        row_start, table_start, columns = starts
        if before is None:
            fits = (row_start, table_start) == (0, 0)
        else:
            fits = (row_start in (0, before[0] + 1) and table_start in (0, before[1] + 1) and
                    (table_start != 0 or row_start == 0))
        if not fits:
            problems.append(f"block {number} records that its row and table begin {starts} blocks back, after {before}")
        if table_start == 0:
            outer = None
            first_row = 0
        if row_start == table_start:
            first_row = max(first_row, cell[2] + max(cell[4], 1)) if cell[6] == 1 else first_row
            if columns != 0:
                problems.append(f"block {number} is in its table's first row, and records {columns} columns")
        elif columns != min(first_row, 255):
            problems.append(f"block {number} records that its table's first row spans {columns} columns, and the row "
                            f"spans {first_row}")
        if cell[6] == 1:
            if outer is not None and outer[0] != cell[0]:
                problems.append(f"block {number} is in table {cell[0]}, and no table has begun since a block of table "
                                f"{outer[0]}")
            elif outer is not None and (outer[1] == cell[1]) != (row_start == outer[2] + number - outer[3]):
                problems.append(f"block {number} is in row {cell[1]}, after a block of row {outer[1]}, and records "
                                f"that its row begins {row_start} blocks back")
            outer = (cell[0], cell[1], row_start, number)
        before = (row_start, table_start)
    return problems


def check_cells(path: Path, made: Path, chapters: list, expected: list, figures: dict) -> list[str]:
    """The cells of each chapter imported whole, as the segment holds them. In the order of their blocks, each cell,
    at its first block, must appear in order among the cells that a plain reading of the document finds. The cells
    the chapter lacks are cells with no block, hidden content, and cells that a sheet turns into something else,
    which only the cascade knows about. A chapter where something hidden, or something made into no cell, shifts
    the tables' numbers or the columns of a row counts as not compared."""
    data = made.read_bytes()
    problems = []
    with zipfile.ZipFile(path) as archive:
        entries: dict[str, zipfile.ZipInfo] = {}
        for info in archive.infolist():
            entries.setdefault(entry_name(info), info)
        for number, ((state, _, _, _, _), (want, _, name)) in enumerate(zip(chapters, expected)):
            # Python's reading of a document that the parser repaired ends at its first mistake.
            if state != "whole" or want != "whole":
                continue
            chapter = reference.segment.read_segment(data, reference.segment.record_of(data, number))
            problems += [f"bn-bundle import: chapter {number} ({name}): {problem}"
                         for problem in starts_problems(chapter["blocks"])]
            written: list[tuple] = []  # Each cell at its first block: a cell around a table appears again after it.
            seen: set[tuple] = set()
            for block in chapter["blocks"]:
                if "table" in block["style"]:
                    cell, from_book = block["style"]["table"]
                    if from_book:
                        problems.append(f"bn-bundle import: chapter {number} ({name}) has a cell that is marked as the "
                                        "book's")
                    if cell not in seen:
                        seen.add(cell)
                        written.append(cell)
            wanted = cells_in(archive.read(entries[name]))
            left = iter(wanted or [])
            if wanted is None or not all(any(cell == there for there in left) for cell in written):
                figures["chapter tables not compared"] = figures.get("chapter tables not compared", 0) + 1
                continue
            figures["chapter cells"] = figures.get("chapter cells", 0) + len(written)
            figures["chapter cells not written"] = figures.get("chapter cells not written", 0) + \
                len(wanted) - len(written)
            figures["chapter tables"] = figures.get("chapter tables", 0) + len({cell[0] for cell in written})
            figures["chapter cells spanning"] = figures.get("chapter cells spanning", 0) + sum(
                1 for cell in written if cell[3] > 1 or cell[4] > 1)
            figures["chapter cells nested"] = figures.get("chapter cells nested", 0) + sum(
                1 for cell in written if cell[6] > 1)
    return problems


def svg_size(data: bytes) -> tuple[int, int] | None | str:
    """A drawing's size in pixels as the drawing viewer computes it, here from the drawing's first element: its
    `width` and `height`, except a percentage; where one is missing, that one from the other and the view box's
    shape; where both are missing, the view box's size, or 300 by 150 if there is none. The arithmetic is the
    firmware's, in 4096ths of a pixel. Returns None for an empty size or no first element, and "not compared"
    where a length has a unit other than `px` or is not a whole number, which only the firmware's parser of SVG
    lengths knows how to round."""
    first: dict[str, str] = {}

    def start(name: str, attributes: dict[str, str]) -> None:
        if not first:
            first.update(attributes)
            first.setdefault("", "")  # So that an element with no attributes still counts as found.
            raise StopIteration

    parser = xml.parsers.expat.ParserCreate()
    parser.StartElementHandler = start
    try:
        parser.Parse(data, True)
    except StopIteration:
        pass
    except xml.parsers.expat.ExpatError:
        return "not compared" if first else None
    if not first:
        return None
    one = 4096

    def length(name: str) -> int | None | str:
        text = first.get(name)
        if text is None:
            return None
        text = text.strip()
        if text.endswith("%"):
            return None
        match = re.fullmatch(r"(\d+)(px)?", text)
        return int(match.group(1)) * one if match else "not compared"

    across, down = length("width"), length("height")
    if "not compared" in (across, down):
        return "not compared"
    box = None
    if "viewBox" in first:
        parts = re.split(r"[\s,]+", first["viewBox"].strip())
        if len(parts) != 4 or not all(re.fullmatch(r"-?\d+", part) for part in parts):
            return "not compared"
        box = [int(part) * one for part in parts]
    boxed = box is not None and box[2] > 0 and box[3] > 0
    if (across is not None and across <= 0) or (down is not None and down <= 0):
        return None
    if across is None and down is None:
        across, down = (box[2], box[3]) if boxed else (300 * one, 150 * one)
    elif across is None:
        across = down * box[2] // box[3] if boxed else 300 * one
    elif down is None:
        down = across * box[3] // box[2] if boxed else 150 * one

    def pixels(side: int) -> int:
        return max(1, (side + one // 2) // one) if side > 0 else 0

    return (pixels(across), pixels(down)) if pixels(across) and pixels(down) else None


def picture_size(data: bytes, kind: str) -> tuple[int, int] | None | str:
    """A picture's size in pixels read a second way: a PNG's and a JPEG's from their headers, by the second
    readings of those formats; a GIF's from its logical screen; a drawing's as svg_size() computes it."""
    if kind == "png":
        reading = reference.png.read_png(data, rows_wanted=False)
        return reading.header[:2] if reading.header and all(reading.header[:2]) else None
    if kind == "jpeg":
        # A header that the second reading can read provides a size, whether or not the firmware draws the picture.
        reading = reference.jpeg.read_jpeg(data, rows_wanted=False)
        return reading.header[:2] if reading.header and all(reading.header[:2]) else None
    if kind == "gif":
        if len(data) < 10 or data[:6] not in (b"GIF87a", b"GIF89a"):
            return None
        width, height = int.from_bytes(data[6:8], "little"), int.from_bytes(data[8:10], "little")
        return (width, height) if width and height else None
    if kind == "svg":
        return svg_size(data)
    return None


def check_pictures(path: Path, made: Path, chapters: list, expected: list, figures: dict) -> list[str]:
    """The pictures of each chapter imported whole, as the segment holds them (read by the second reading of a
    segment). In their order, they must appear among the pictures that Python finds in the document, each with the
    number that the manifest assigns to the file its address points to. The pictures the chapter lacks are hidden
    or inside a rule, which only the cascade knows about. And each picture that the chapter's directory lists must
    have the size that a second reading of its file finds, or no size where that reading finds none."""
    said = reference.bundle.book_says(path)
    numbers, picture_files = said["picture_numbers"], said["picture_files"]
    read: dict[int, tuple[int, int] | None | str] = {}
    data = made.read_bytes()
    problems = []
    with zipfile.ZipFile(path) as archive:
        entries: dict[str, zipfile.ZipInfo] = {}
        for info in archive.infolist():
            entries.setdefault(entry_name(info), info)
        for number, ((state, _, _, _, _), (want, _, name)) in enumerate(zip(chapters, expected)):
            # Python's reading of a document that the parser repaired ends at its first mistake.
            if state != "whole" or want != "whole":
                continue
            chapter = reference.segment.read_segment(data, reference.segment.record_of(data, number))
            written = [item for block in chapter["blocks"] for item in block["items"] if item[0] == "picture"]
            picture = reference.segment.KINDS.index("picture") + 1
            alone = sum(1 for block in chapter["blocks"] if block["kind"] == picture)
            folder = reference.sheets.folder_of(name.encode("utf-8", "surrogateescape"))
            wanted = pictures_in(archive.read(entries[name]), folder, numbers)
            left = iter(wanted)
            if not all(any(item[1] == there for there in left) for item in written):
                problems.append(f"bn-bundle import: chapter {number} ({name}) has the pictures "
                                f"{[item[1] for item in written][:12]}, which are not among Python's "
                                f"{wanted[:12]} in their order")
            figures["chapter pictures"] = figures.get("chapter pictures", 0) + len(written)
            figures["chapter pictures known"] = figures.get("chapter pictures known", 0) + sum(
                1 for item in written if item[1] != NO_PICTURE)
            figures["chapter pictures alone"] = figures.get("chapter pictures alone", 0) + alone
            figures["chapter pictures not written"] = figures.get("chapter pictures not written", 0) + \
                len(wanted) - len(written)
            for shown in chapter["shown"]:
                if shown not in read:
                    if shown in picture_files:
                        file, kind = picture_files[shown]
                        try:
                            read[shown] = picture_size(archive.read(entries[file]), kind)
                        except Exception:  # The entry cannot be read out of the ZIP file.
                            read[shown] = "not compared"
                    else:
                        read[shown] = None
                theirs = read[shown]
                if isinstance(theirs, tuple) and max(theirs) > 65535:
                    theirs = None
                if theirs == "not compared":
                    figures["chapter sizes not compared"] = figures.get("chapter sizes not compared", 0) + 1
                    continue
                mine = chapter["sizes"].get(shown)
                if mine != theirs:
                    problems.append(f"bn-bundle import: chapter {number} ({name}) has picture {shown} "
                                    f"{'of no size' if mine is None else 'of %dx%d' % mine}; a second reading of its "
                                    f"file finds {'none' if theirs is None else '%dx%d' % theirs}")
                key = "chapter sizes read" if mine is not None else "chapter sizes none"
                figures[key] = figures.get(key, 0) + 1
    return problems


def check_chapters(bundle: str, pages: str, walk_all: bool, path: Path, made: Path, figures: dict) -> list[str]:
    """The book's chapters: how `bn-bundle import` reports that each document of the spine ended, compared with
    how Python's reading of the book expects it to end; and `bn-pages walk` over the chapters, or over the first
    short ones."""
    try:
        expected = expected_chapters(path)
    except Exception:  # Whatever a book can do to a parser: check_package has reported it.
        figures["chapters not compared"] = 1
        return []
    result = run(bundle, "import", str(path), str(made), "all")
    lines = result.stdout.decode("utf-8", "replace").splitlines()
    if result.returncode != 0 or not lines or not lines[-1].startswith("memory "):
        return [f"bn-bundle import: exited with {result.returncode}: {(result.stderr or result.stdout)[-160:]!r}"]
    chapters = []
    for line in lines[:-1]:
        words = line.split(" path=", 1)[0].split(" ")
        if len(words) < 6 or words[0] != "chapter" or " path=" not in line:
            return [f"bn-bundle import: a line that describes no chapter: {line[:120]!r}"]
        said = dict(word.split("=", 1) for word in words[3:])
        chapters.append((words[2], said["reason"], int(said["blocks"]), int(said["characters"]), line.split(" path=", 1)[1]))
    if len(chapters) != len(expected):
        return [f"bn-bundle import: {len(chapters)} chapters, and the book's spine has {len(expected)} items"]
    problems = []
    for number, ((state, reason, _, _, said_path), (want, reasons, name)) in enumerate(zip(chapters, expected)):
        # A document that Python reads whole may still need more memory
        # than the tool provides the parser: the tool reports that, and the
        # script counts it.
        if want == "whole" and state in ("cut-short", "refused") and reason == "no-memory":
            figures["chapters short of memory"] = figures.get("chapters short of memory", 0) + 1
        elif want.startswith("repaired or ") and state == "whole" and reason == "none":
            figures["chapters repaired"] = figures.get("chapters repaired", 0) + 1
        elif state not in want.split(" or ") or reason not in reasons:
            problems.append(f"bn-bundle import: chapter {number} ({name}) is {state}, reason {reason}; Python's "
                            f"reading expects {want}, reason {' or '.join(reasons)}")
        plain = name.isascii() and name.isprintable() and " " not in name and "\\" not in name
        if state in ("whole", "cut-short") and plain and said_path != name:
            problems.append(f"bn-bundle import: chapter {number} is from {said_path!r}, and the spine names {name!r}")
        figures[f"chapters {state}"] = figures.get(f"chapters {state}", 0) + 1
    imported = [(number, blocks, characters) for number, (state, _, blocks, characters, _) in enumerate(chapters)
                if state in ("whole", "cut-short")]
    figures["chapter blocks"] = sum(blocks for _, blocks, _ in imported)
    figures["chapter characters"] = sum(characters for _, _, characters in imported)
    if problems:
        return problems[:4]
    problems = check_pictures(path, made, chapters, expected, figures)
    problems += check_cells(path, made, chapters, expected, figures)
    if problems:
        return problems[:4]

    # The walk: over the whole book at once, or over each of the first
    # chapters that are neither empty nor long.
    if walk_all:
        walks = [((), len(imported), sum(blocks for _, blocks, _ in imported),
                  sum(characters for _, _, characters in imported))] if imported else []
    else:
        short = [chapter for chapter in imported if 0 < chapter[2] <= MAX_WALKED_CHARACTERS][:MAX_WALKED_CHAPTERS]
        walks = [((str(number),), 1, blocks, characters) for number, blocks, characters in short]
    for which, count, blocks, characters in walks:
        result = run(pages, "walk", str(made), *which)
        said = result.stdout.decode("utf-8", "replace").splitlines()
        what = f"bn-pages walk{''.join(' ' + word for word in which)}"
        if result.returncode != 0 or len(said) < 3:
            problems.append(f"{what}: exited with {result.returncode}: {(result.stdout + result.stderr)[-200:]!r}")
            continue
        match = re.fullmatch(r"chapters (\d+), pages (\d+), lines (\d+), blocks (\d+), characters (\d+)", said[-3])
        if match is None or not said[-2].endswith(": all agree with the pages"):
            problems.append(f"{what}: its last lines are {said[-3:]!r}")
            continue
        walked = [int(figure) for figure in match.groups()]
        if (walked[0], walked[3], walked[4]) != (count, blocks, characters):
            problems.append(f"{what}: {walked[0]} chapters of {walked[3]} blocks and {walked[4]} characters; the import "
                            f"reported {count} of {blocks} blocks and {characters} characters")
        figures["chapters walked"] = figures.get("chapters walked", 0) + walked[0]
        figures["pages walked"] = figures.get("pages walked", 0) + walked[1]
        figures["lines walked"] = figures.get("lines walked", 0) + walked[2]
    return problems[:4]


def check_bundle(tool: str, pages: str, walk_all: bool, path: Path, figures: dict) -> list[str]:
    """The book's bundle: what `bn-bundle make` writes, read a second way and compared with the book as Python
    reads it; and then its chapters."""
    # The table of contents that the firmware uses, as tables_of_contents()
    # reads it: none, a file that holds no table, or its entries.
    entries: list[tuple] | None = []
    whole = True
    try:
        tables = tables_of_contents(path)
        read_by = "nav" if "nav" in tables else "ncx" if "ncx" in tables else None
        if read_by is not None and tables[read_by] is None:
            whole = False
        elif read_by is not None:
            for _, summed in tables[read_by]:
                depth, document, fragment, label = summed.split(b"\t", 3)
                entries.append((int(depth), None if document == b"-" else int(document),
                                b"" if fragment == b"-" else fragment, label))
    except Exception:  # Whatever a book can do to a parser: check_tables has reported it.
        entries = None
    with tempfile.TemporaryDirectory(prefix="bn-check-books-") as work:
        made = Path(work) / "book.bundle"
        problems = bundle_tool.compare(tool, path, made, entries, whole)
        if not problems:
            bundle = reference.bundle.read_bundle(made.read_bytes())
            figures["bundles"] = 1
            figures["bundle bytes"] = [made.stat().st_size]
            figures["bundle pictures"] = [len(bundle["pictures"])]
            figures["bundle contents"] = [len(bundle["contents"])]
            figures["bundle records"] = len(bundle["spine"]) + len(bundle["pictures"]) + len(bundle["contents"])
            if bundle["amiss"] & reference.bundle.CONTENTS_NOT_WHOLE:
                figures["bundle contents not whole"] = 1
            if entries is None:
                figures["bundle contents not compared"] = 1
            problems = check_chapters(tool, pages, walk_all, path, made, figures)
            problems += check_on_x4(tool, path, Path(work) / "x4.bundle", figures)
    return problems


def check_on_x4(tool: str, path: Path, made: Path, figures: dict) -> list[str]:
    """Whether an X4 can open the book: `bn-bundle make` with the memory that an X4 provides, for a book whose bundle
    the tool makes when it has as much memory as any book needs. Counts a book that is refused for lack of memory,
    which is a limit of the device. Any other failure is a difference."""
    result = run(tool, "make", path, made, env=environment_with({"BN_DEVICE": "x4"}))
    if result.returncode == 0:
        figures["made on an x4"] = 1
    elif result.returncode == 1 and result.stderr.rstrip().endswith(b": no memory"):
        figures["refused by an x4"] = [str(path)]
    else:
        return [f"bn-bundle make with the memory of an X4: exited with {result.returncode}: {result.stderr[-160:]!r}"]
    return []


def check_book(arguments: tuple[str, str, str, str, str, str, str, str, str, bool, str]
               ) -> tuple[str, list[str], dict]:
    (zip_tool_path, xml_tool_path, epub_tool_path, css_tool_path, png_tool_path, gif_tool_path, jpeg_tool_path,
     bundle_tool_path, pages_tool_path, walk_all, name) = arguments
    path = Path(name)
    # The script sums a number over the books, and keeps a list with one item per book.
    figures: dict = {}
    problems: list[str] = []
    try:
        problems += check_zip(zip_tool_path, path, figures)
        problems += check_xml(xml_tool_path, path, figures)
        problems += check_package(epub_tool_path, path, figures)
        problems += check_tables(epub_tool_path, path, figures)
        problems += check_css(css_tool_path, path, figures)
        problems += check_sheets(css_tool_path, path, figures)
        problems += check_cascade(css_tool_path, path, figures)
        problems += check_png(png_tool_path, path, figures)
        problems += check_gif(gif_tool_path, path, figures)
        problems += check_jpeg(jpeg_tool_path, path, figures)
        problems += check_bundle(bundle_tool_path, pages_tool_path, walk_all, path, figures)
        count_documents(path, figures)
    except Exception as error:  # A book that the comparison itself trips over is a finding, not a crash.
        problems.append(f"the comparison failed: {error!r}")
    return name, problems, figures


def spread(values: list[int]) -> str:
    """The median of some figures, the value that nine in ten of them are within, and the largest."""
    values = sorted(values)
    return (f"{values[len(values) // 2]} at the median, {values[min(len(values) - 1, (len(values) * 9) // 10)]} for nine "
            f"in ten, {values[-1]} at the most")


def print_css_report(totals: dict, books: int) -> None:
    """What the style sheets lost to what the CSS reader does not read, from every book's figures."""
    print(f"\nStyle sheets: {totals.get('css_rules', 0)} rules read, with {totals.get('css_declarations', 0)} "
          f"declarations; {totals.get('css_dropped', 0)} items skipped, in {books} books:")
    kinds = sorted(((count, key.split("\t")[1]) for key, count in totals.items()
                    if key.startswith("dropped\t") and key.count("\t") == 1), reverse=True)
    for count, kind in kinds:
        print(f"  {count:8}  in {totals.get('books dropped' + chr(9) + kind, 0):4} books  {kind}")
    for kind, most in (("property", 30), ("pseudo-class", 12), ("pseudo-element", 8), ("at-rule", 8), ("media block", 12)):
        named = sorted(((count, key.split("\t", 2)[2]) for key, count in totals.items()
                        if key.startswith(f"dropped\t{kind}\t")), reverse=True)
        if not named:
            continue
        print(f"  {kind}, the {min(most, len(named))} of {len(named)} skipped most often:")
        for count, text in named[:most]:
            in_books = totals.get(f"books dropped\t{kind}\t{text}", 0)
            print(f"    {count:8}  in {in_books:4} books  {text}")
    values = totals.get("css_families", 0)
    if values:
        def share(key: str) -> str:
            return f"{totals.get(key, 0)} ({100 * totals.get(key, 0) / values:.1f}%)"
        print(f"\nFamily classes: {values} font-family values in the sheets of {totals.get('books css_families', 0)} "
              "books:")
        print(f"  classified by a keyword {share('css_families_keyword')}, by a known name {share('css_families_name')}, "
              f"by nothing {share('css_families_unclassed')} in {totals.get('books css_families_unclassed', 0)} books")
        print("  their classes: " + ", ".join(f"{kind} {totals.get('css_families_' + kind, 0)}"
                                             for kind in ("serif", "sans", "mono", "script", "other")))
        named = sorted(((totals.get("books " + key, 0), count, key.split("\t", 1)[1]) for key, count in totals.items()
                        if key.startswith("unclassed\t")), reverse=True)
        if named:
            print(f"  the values that nothing classified, the {min(20, len(named))} of {len(named)} in the most books:")
            for in_books, count, names in named[:20]:
                print(f"    {count:8}  in {in_books:4} books  {names}")
    if totals.get("table bytes"):
        sizes = totals["table bytes"]
        print(f"\nA table of all a book's rules, in the {len(sizes)} books with style sheets:")
        print(f"  bytes: {spread(sizes)}")
        print(f"  rules kept: {spread(totals['table rules'])}")
        print(f"  nodes: {spread(totals['table nodes'])}")
        print("  books whose table is over 8 KB, 12 KB, 16 KB, 20 KB and 24 KB: " +
              ", ".join(str(sum(1 for size in sizes if size > limit)) for limit in (8192, 12288, 16384, 20480, 24576)))
        print(f"  rules left out of a table of 64 KB: {totals.get('table_left_out', 0)}")
    if totals.get("level bytes"):
        print(f"  bytes stored for each open element, in the documents that the script compared: "
              f"{spread(totals['level bytes'])}")
        print(f"  the most work for one element: {spread(totals['most work'])}")
    if totals.get("styles_documents"):
        print(f"\nComputed element styles, in the {totals['styles_documents']} documents that the script compared: "
              f"{totals.get('styles_elements', 0)} elements, with {totals.get('styles_lines', 0)} lines of computed "
              "values:")
        print(f"  languages a document's elements name between them: {spread(totals['most languages'])}")
        kinds = sorted(((count, key.split("\t")[1]) for key, count in totals.items()
                        if key.startswith("styles left out\t")), reverse=True)
        if not kinds:
            print("  nothing was left out")
        names = {"styles_too_deep": "element nested too deep", "page_margins": "page margin or padding",
                 "inherits_of_own": "inherit on a non-inherited property",
                 "languages_left_out": "language tag that does not fit",
                 "not_shown": "mathematics or ruby annotation", "nowraps_wrapped": "white-space nowrap"}
        for count, kind in kinds:
            in_books = totals.get("books styles left out" + chr(9) + kind, 0)
            print(f"  left out: {count:6}  in {in_books:4} books  {names.get(kind, kind)}")
    if totals.get("blocks_documents"):
        def counted(kind: str) -> int:
            return totals.get("blocks counted" + chr(9) + kind, 0)

        def in_books(kind: str) -> int:
            return totals.get("books blocks counted" + chr(9) + kind, 0)

        print(f"\nThe blocks of the {totals['blocks_documents']} documents that the script compared: "
              f"{counted('blocks')} blocks:")
        print(f"  {counted('paragraphs')} paragraphs, {counted('headings')} headings, {counted('list_items')} list "
              f"items, {counted('cells')} table cells, {counted('rules')} rules")
        for kind, words in (("markers", "a list item's marker, on the item's first block"),
                            ("line_ends", "a line ended by br, or an empty item's line"), ("pictures", "a picture"),
                            ("first_letters", "a first letter with its own style"),
                            ("floated_letters", "of those, floated: a drop cap"),
                            ("begin_floated", "a block that begins in floated text"),
                            ("floated", "a block inside a floated element"),
                            ("notes", "a block of a note's text"),
                            ("centered", "a block centered by its margins"),
                            ("in_cells", "a block in a table cell, which records where the cell is"),
                            ("tables_left_out", "a table nested deeper than the tracked depth, or a rowspan beyond "
                                                "the tracked columns"),
                            ("lists_left_out", "a reversed list past those whose items are counted"),
                            ("markers_left_out", "an outer item's marker past those a block keeps"),
                            ("drawings_left_out", "a drawing (svg) with text, a line end or a rule in it, or no "
                                                  "picture")):
            print(f"  {counted(kind):8}  in {in_books(kind):4} books  {words}")
        print(f"  the most work for one call: {spread(totals['blocks most work'])}")
    print(f"\nWhat documents ask for: {totals.get('asked documents', 0)} documents receive "
          f"{totals.get('asked sheets', 0)} sheets, and {totals.get('own styles', 0)} of the documents have rules of "
          "their own:")
    if totals.get("sheets read"):
        print(f"  sheets a book's documents ask for between them: {spread(totals['sheets read'])}")
        print(f"  the most sheets that one document receives: {spread(totals['most sheets'])}")
        print(f"  bytes for the names of a book's sheets: {spread(totals['sheets names'])}")
    if totals.get("own style bytes"):
        print(f"  bytes of a document's own `<style>` text, where it has any: {spread(totals['own style bytes'])}")
    kinds = sorted(((count, key.split("\t")[1]) for key, count in totals.items() if key.startswith("left out\t")),
                   reverse=True)
    if not kinds:
        print("  nothing was left out")
    for count, kind in kinds:
        print(f"  left out: {count:6}  in {totals.get('books left out' + chr(9) + kind, 0):4} books  {kind}")
    if totals.get("most spine reads by place"):
        print(f"\nThe spines, in reading order: {totals.get('spine asked documents', 0)} documents, and the reads of "
              "the file needed to find their sheets:")
        print(f"  each document opened from the place that the package records: {totals.get('spine reads by place', 0)} "
              f"in all; for a book, {spread(totals['most spine reads by place'])}")
        if totals.get("most spine reads by name"):
            print(f"  each document found in the ZIP file by its name: {totals.get('spine reads by name', 0)} in "
                  f"all; for a book, {spread(totals['most spine reads by name'])}")
        if totals.get("spine_not_compared"):
            print(f"  books whose spine was not compared with the second implementation: {totals['spine_not_compared']}")


def print_document_report(totals: dict) -> None:
    """What the documents of the spines hold, from every book's figures."""
    sizes = totals.get("document bytes", [])
    print(f"\nThe documents of the spines: {len(sizes)} of them, in {len(totals.get('most bytes', []))} books:")
    if not sizes:
        return
    for key, what in (("bytes", "bytes of a document"), ("paragraphs", "paragraphs in a document"),
                      ("largest", "bytes of a document's largest paragraph"), ("ids", "ids in a document"),
                      ("id bytes", "bytes of the names of a document's ids"),
                      ("longest id", "bytes of the longest name of an id in a document")):
        print(f"  {what}: {spread(totals[f'document {key}'])}")
    print(f"  documents with a paragraph over {', '.join(str(size // 1024) for size in PARAGRAPH_SIZES[:-1])} and "
          f"{PARAGRAPH_SIZES[-1] // 1024} KB: " +
          ", ".join(str(sum(1 for largest in totals["document largest"] if largest > size)) for size in PARAGRAPH_SIZES))
    # The report names a book once for each figure: by its own document that has the most.
    for key, what in (("largest", "the largest paragraphs, in bytes"), ("paragraphs", "the most paragraphs in one document"),
                      ("ids", "the most ids in one document"), ("bytes", "the largest documents, in bytes")):
        print(f"  the books with {what}:")
        for value, book, name in sorted(totals[f"most {key}"], reverse=True)[:MOST_NAMED]:
            print(f"    {value:8}  {book}: {name}")


def check_sums(sums: Path) -> tuple[int, list[str]]:
    """Checks the folder of a SHA256SUMS file against it. Returns how many files it lists, and what is wrong."""
    problems = []
    listed = set()
    for line in sums.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        digest, _, name = line.partition("  ")
        file = sums.parent / name
        listed.add(file.resolve())
        if not file.is_file():
            problems.append(f"{file}: listed in {sums.name} and missing")
        elif hashlib.sha256(file.read_bytes()).hexdigest() != digest:
            problems.append(f"{file}: its SHA-256 differs from the one that {sums.name} lists")
    for book in books_under(sums.parent):
        if book.resolve() not in listed:
            problems.append(f"{book}: not listed in {sums}")
    return len(listed), problems


def read_not_compared(file: Path) -> tuple[dict[Path, dict[str, int]], list[str]]:
    """The counts that a file named NOT-COMPARED states for each book beside or below it, and what is wrong with the
    file. A line is a count, its name (NOT_COMPARED) and the book, with spaces between them, and a line that begins
    with # is a comment."""
    stated: dict[Path, dict[str, int]] = {book.resolve(): {} for book in books_under(file.parent)}
    problems = []
    for number, line in enumerate(file.read_text(encoding="utf-8").splitlines(), start=1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split(None, 2)
        if len(fields) < 3 or not fields[0].isdecimal() or fields[1] not in NOT_COMPARED:
            problems.append(f"{file}:{number} is not a count, the name of a count and a book: {line}")
            continue
        count, name, book = fields
        counts = stated.get((file.parent / book).resolve())
        if counts is None or name in counts:
            problems.append(f"{file}:{number} names {'a book that is not there' if counts is None else 'a count twice'}: "
                            f"{line}")
            continue
        counts[name] = int(count)
    return stated, problems


def compare_with_stated(stated: dict[str, int], figures: dict) -> list[str]:
    """Where a book's counts of what was not compared differ from the ones that NOT-COMPARED states."""
    return [f"{figures.get(key, 0)} {name}, and NOT-COMPARED states {stated.get(name, 0)}"
            for name, key in NOT_COMPARED.items() if figures.get(key, 0) != stated.get(name, 0)]


def books_under(place: Path) -> list[Path]:
    if place.is_file():
        return [place]
    found = []
    for folder, _, names in os.walk(place, followlinks=True):
        found += [Path(folder) / name for name in names if name.lower().endswith(".epub") and not name.startswith(".")]
    return sorted(found)


def find_tool(given: str | None, build: str | None, part: str, name: str) -> str | None:
    if given:
        return str(Path(given).resolve())
    builds = [Path(build)] if build else [REPOSITORY / "build" / "host-release", REPOSITORY / "build" / "host"]
    for folder in builds:
        tool = folder / "tools" / part / (name + (".exe" if os.name == "nt" else ""))
        if tool.is_file():
            return str(tool.resolve())
    return None


def main() -> int:
    parser = argparse.ArgumentParser(usage=__doc__, add_help=False)
    parser.add_argument("--tools")
    parser.add_argument("--zip")
    parser.add_argument("--xml")
    parser.add_argument("--epub")
    parser.add_argument("--css")
    parser.add_argument("--png")
    parser.add_argument("--gif")
    parser.add_argument("--jpeg")
    parser.add_argument("--bundle")
    parser.add_argument("--pages")
    parser.add_argument("--css-report", action="store_true")
    parser.add_argument("--document-report", action="store_true")
    parser.add_argument("--walk-all", action="store_true")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("places", nargs="+")
    options = parser.parse_args()
    # The output is UTF-8, in lines that end in a line feed alone, on every system: on Windows, Python would
    # otherwise end each line with a carriage return as well, and write what it could of the text in the "ANSI"
    # code page.
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    sys.stderr.reconfigure(encoding="utf-8", newline="\n")
    tools = [find_tool(options.zip, options.tools, "zip", "bn-zip"), find_tool(options.xml, options.tools, "xml", "bn-xml"),
             find_tool(options.epub, options.tools, "epub", "bn-epub"), find_tool(options.css, options.tools, "css", "bn-css"),
             find_tool(options.png, options.tools, "png", "bn-png"),
             find_tool(options.gif, options.tools, "gif", "bn-gif"),
             find_tool(options.jpeg, options.tools, "jpeg", "bn-jpeg"),
             find_tool(options.bundle, options.tools, "bundle", "bn-bundle"),
             find_tool(options.pages, options.tools, "pages", "bn-pages")]
    if None in tools:
        print("check-books: bn-zip, bn-xml, bn-epub, bn-css, bn-png, bn-gif, bn-jpeg, bn-bundle and bn-pages are not "
              "all built: cmake --build --preset host-release", file=sys.stderr)
        return 2
    places = [Path(place) for place in options.places]
    missing = [place for place in places if not place.exists()]
    if missing:
        print(f"check-books: there is no {missing[0]}", file=sys.stderr)
        return 2

    wrong = 0
    listed = 0
    misstated = 0
    stated: dict[Path, dict[str, int]] = {}
    for place in places:
        if not place.is_dir():
            continue
        for folder, _, names in os.walk(place, followlinks=True):
            if "SHA256SUMS" in names:
                count, problems = check_sums(Path(folder) / "SHA256SUMS")
                listed += count
                wrong += len(problems)
                for problem in problems:
                    print(f"CHANGED  {problem}")
            if "NOT-COMPARED" in names:
                counts, problems = read_not_compared(Path(folder) / "NOT-COMPARED")
                stated.update(counts)
                misstated += len(problems)
                for problem in problems:
                    print(f"MISSTATED  {problem}")

    books = [book for place in places for book in books_under(place)]
    if not books:
        print("check-books: found no EPUB files", file=sys.stderr)
        return 2
    totals: dict = {}
    different = 0
    as_stated = 0
    with concurrent.futures.ProcessPoolExecutor(max_workers=max(1, options.jobs)) as pool:
        for name, problems, figures in pool.map(check_book, [(*tools, options.walk_all, str(book)) for book in books],
                                                chunksize=2):
            for key, value in figures.items():
                totals[key] = totals.get(key, [] if isinstance(value, list) else 0) + value
            counts = stated.get(Path(name).resolve())
            # The counts of a book that has a difference may be incomplete.
            if counts is not None and not problems:
                problems = compare_with_stated(counts, figures)
                as_stated += not problems
            if problems:
                different += 1
                for problem in problems:
                    print(f"DIFFERENT  {name}: {problem}")

    print(f"{len(books)} books: {totals.get('entries', 0)} entries in their ZIP files, {totals.get('documents', 0)} XML "
          f"documents with {totals.get('events', 0)} events, {totals.get('spine', 0)} documents in their spines, "
          f"{totals.get('tables', 0)} readings of tables of contents with {totals.get('toc_entries', 0)} entries, "
          f"{totals.get('sheets', 0)} style sheets with {totals.get('css_rules', 0)} rules, "
          f"{totals.get('asked sheets', 0)} sheets asked for by {totals.get('asked documents', 0)} documents, "
          f"{totals.get('cascade_set', 0)} "
          f"properties set for {totals.get('cascade_elements', 0)} elements of {totals.get('cascade_documents', 0)} "
          f"documents, {totals.get('pngs', 0)} PNG pictures of {totals.get('png_pixels', 0)} pixels, "
          f"{totals.get('gifs', 0)} GIF pictures of {totals.get('gif_pixels', 0)} pixels, "
          f"{totals.get('jpegs', 0)} JPEG pictures of {totals.get('jpeg_pixels', 0)} pixels, "
          f"{totals.get('bundles', 0)} bundles of {totals.get('bundle records', 0)} records.")
    if totals.get("png room"):
        print(f"Memory for the rows of a book's widest PNG picture, in bytes: {spread(totals['png room'])}; over the "
              f"{len(totals['png room'])} books that have one.")
    for key in sorted(key for key in totals if key.startswith("png ") and key != "png room"):
        print(f"{totals[key]} PNG pictures end with the status {key[4:]}, by the tool and by Python alike.")
    if totals.get("gif room"):
        print(f"Memory for the row of a book's widest GIF picture, in bytes: {spread(totals['gif room'])}; over the "
              f"{len(totals['gif room'])} books that have one.")
    for key in sorted(key for key in totals if key.startswith("gif ") and key != "gif room"):
        print(f"{totals[key]} GIF pictures end with the status {key[4:]}, by the tool and by Python alike.")
    if totals.get("jpeg room"):
        print(f"Memory for the rows of a book's widest JPEG picture read at its whole size, in bytes: "
              f"{spread(totals['jpeg room'])}; over the {len(totals['jpeg room'])} books that have one.")
    for key in sorted(key for key in totals if key.startswith("jpeg ") and key != "jpeg room"):
        print(f"{totals[key]} JPEG pictures end with the status {key[5:]}, by the tool and by Python alike.")
    if totals.get("bundle bytes"):
        print(f"A book's bundle before any chapter is imported, in bytes: {spread(totals['bundle bytes'])}; its "
              f"pictures: {spread(totals['bundle pictures'])}; the entries of its contents: "
              f"{spread(totals['bundle contents'])}.")
    if totals.get("bundle contents not whole"):
        print(f"{totals['bundle contents not whole']} bundles record that their contents do not hold the book's whole "
              "table of contents, by the tool and by Python alike.")
    if totals.get("made on an x4") or totals.get("refused by an x4"):
        refused = totals.get("refused by an x4", [])
        print(f"An X4, which has as little memory as any device, refuses {len(refused)} of the books whose bundles were "
              f"made{': its memory cannot hold their packages:' if refused else '.'}")
        for book in refused:
            print(f"  {book}")
    if totals.get("bundle contents not compared"):
        print(f"{totals['bundle contents not compared']} bundles' contents were not compared: Python could not read "
              "the book's tables of contents.")
    states = [(key, totals.get(f"chapters {key}", 0)) for key in ("whole", "cut-short", "refused", "no-document")]
    if any(count for _, count in states):
        print("The documents of their spines, imported: " + ", ".join(f"{count} {key}" for key, count in states) +
              ", by the tool and by Python alike; the chapters have "
              f"{totals.get('chapter blocks', 0)} blocks and {totals.get('chapter characters', 0)} characters.")
        print(f"Their pictures: {totals.get('chapter pictures', 0)}, of which {totals.get('chapter pictures known', 0)} "
              f"are the book's and {totals.get('chapter pictures alone', 0)} stand alone, each in its order among "
              "those that Python finds in the documents by their addresses; "
              f"{totals.get('chapter pictures not written', 0)} that Python finds are not written, because they are "
              "hidden.")
        print(f"The sizes of the pictures that their directories list: {totals.get('chapter sizes read', 0)} read, "
              f"{totals.get('chapter sizes none', 0)} with no size, each as a second reading of the file finds it; "
              f"{totals.get('chapter sizes not compared', 0)} drawings not compared, because the second reading "
              "does not round their lengths.")
        print(f"Their tables' cells: {totals.get('chapter cells', 0)} in {totals.get('chapter tables', 0)} tables, "
              f"of which {totals.get('chapter cells spanning', 0)} span more than one row or column and "
              f"{totals.get('chapter cells nested', 0)} are in a table inside another, each in its order among those "
              f"that Python finds; {totals.get('chapter cells not written', 0)} that Python finds have no block, are "
              f"hidden or are not cells by their style; {totals.get('chapter tables not compared', 0)} chapters not "
              "compared, because something hidden or not a cell shifts the cells after it.")
        print(f"bn-pages walked {totals.get('chapters walked', 0)} of the chapters, in {totals.get('pages walked', 0)} "
              f"pages of {totals.get('lines walked', 0)} lines: it reached every page three ways, and all three "
              "agree.")
    if totals.get("chapters repaired"):
        print(f"{totals['chapters repaired']} chapters are whole because the importer's parser repaired mistakes in "
              "their XHTML that end Python's reading; their pictures and cells were not compared.")
    if totals.get("chapters short of memory"):
        print(f"{totals['chapters short of memory']} chapters are cut short or refused because the parser ran out of "
              "memory, a limit that Python's reading does not have.")
    if totals.get("chapters not compared"):
        print(f"{totals['chapters not compared']} books' chapters were not imported: Python could not read the "
              "book's package.")
    if totals.get("most largest"):
        print(f"Of the {len(totals['document bytes'])} documents of their spines, a book's largest paragraph, in bytes: "
              f"{spread([value for value, _, _ in totals['most largest']])}; the most paragraphs in one of its "
              f"documents: {spread([value for value, _, _ in totals['most paragraphs']])}; the most ids in one: "
              f"{spread([value for value, _, _ in totals['most ids']])}.")
    kinds = sorted(key for key in totals if key.startswith("spine of kind\t"))
    if kinds:
        print("Items of the spines that are not XHTML by their media type, and were not counted: " +
              ", ".join(f"{totals[key]} of the kind {key.split(chr(9))[1]}" for key in kinds) + ".")
    if totals.get("spine not there"):
        print(f"Items of the spines that are files their books do not have: {totals['spine not there']}.")
    if totals.get("documents given up"):
        print(f"{totals['documents given up']} documents of the spines were not counted: Python's HTML parser gave "
              "up on them.")
    if options.css_report:
        print_css_report(totals, len(books))
    if options.document_report:
        print_document_report(totals)
    if totals.get("sheets_not_compared"):
        print(f"{totals['sheets_not_compared']} books' document sheets were not compared with the second "
              "implementation: the tool had no room for a sheet, or a sheet was damaged.")
    if totals.get("blocks_not_compared"):
        print(f"{totals['blocks_not_compared']} documents' blocks were not compared with the second computation: an "
              "element was nested deeper than the tool keeps.")
    if totals.get("cascade_not_compared"):
        print(f"{totals['cascade_not_compared']} documents were not compared with the second computation of the "
              "cascade: the tool left out a rule, or an element was nested too deep or had too many tests of its "
              "attributes.")
    if totals.get("not_xml"):
        print(f"{totals['not_xml']} documents are not XML, by the tools and by Python's expat alike.")
    if stated:
        print(f"{as_stated} of the {len(stated)} books that NOT-COMPARED covers have the counts that it states of what "
              "their chapters lack and of what was not compared.")
    if listed:
        print(f"{listed} files listed in SHA256SUMS: {'all there and unchanged' if not wrong else 'NOT all as listed'}.")
    if different or wrong or misstated:
        print(f"NOT THE SAME: {different} books on which the tools and Python differ, {wrong} files not as listed"
              f"{f', {misstated} lines of NOT-COMPARED that state nothing' if misstated else ''}.")
        return 1
    print("The tools and Python agree about every book.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
