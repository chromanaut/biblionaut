#!/usr/bin/env python3
"""End-to-end check of bn-xml, and through it of the XML parser, run by CTest.

The unit tests state what the parser should produce from documents written
for them. Here the test compares what the parser produces from a document
with what another parser produces from the same one: the expat that comes
with Python, which is a separate build of the library, of a different
version, configured differently, and driven by different code
(reference/xml_events.py). Every event must agree: each element, each attribute in order, all the text, and each
entity left unexpanded.

It also checks the documents that an EPUB holds, read out of the ZIP file
as the firmware reads them, and that bn-xml refuses what is not XML. And it
breaks chapters in each of the ways that the parser repairs, and checks that
bn-xml, repairing them, reports what Python's expat reports for the chapters
before they were broken.

usage: xml_tool.py BN_XML WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from reference.xml_events import checksum, expat_events  # noqa: E402
from support import Failure, expect  # noqa: E402

XHTML_DOCTYPE = ('<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" '
                 '"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">')


def words(rng: random.Random, count: int) -> str:
    pool = ["the", "reader", "turned", "a", "page", "and", "then", "another", "naïve", "café", "—",
            "文字", "night", "fell", "quietly", "\U0001F600"]
    return " ".join(rng.choice(pool) for _ in range(count))


def chapter(seed: int, paragraphs: int) -> str:
    """XHTML as in a chapter of an EPUB 2 book, with a little of everything."""
    rng = random.Random(seed)
    parts = ['<?xml version="1.0" encoding="utf-8"?>\n', XHTML_DOCTYPE, "\n",
             '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en">\n',
             f"<head><title>{words(rng, 3)} &amp; {words(rng, 2)}</title>",
             '<link rel="stylesheet" type="text/css" href="../styles/main%20one.css"/></head>\n',
             "<body class=\"chapter  wide\" id='c1'>\n<!-- a comment, which is not told of -->\n"]
    for number in range(paragraphs):
        kind = rng.randrange(8)
        if kind == 0:
            parts.append(f'<h2 id="h{number}">{words(rng, 4)}</h2>\n')
        elif kind == 1:
            parts.append(f'<p class="first">{words(rng, 6)}&nbsp;&mdash;&nbsp;{words(rng, 5)}&hellip;</p>\n')
        elif kind == 2:
            parts.append(f"<p>{words(rng, 5)} <i>{words(rng, 2)} <b>{words(rng, 1)}</b></i> &lt;{words(rng, 3)}&gt; "
                         f"&#169; &#x2014; &quot;{words(rng, 2)}&quot;</p>\n")
        elif kind == 3:
            parts.append(f'<div epub:type="footnote"><img src="images/pic{number}.jpg" alt="{words(rng, 3)}"\n'
                         f'     title="a\ttab and a\nline end"/><br/></div>\n')
        elif kind == 4:
            parts.append(f"<p><![CDATA[{words(rng, 4)} < & > ]]]]><![CDATA[>]]>{words(rng, 2)}</p><?pi {number}?>\n")
        else:
            parts.append(f"<p>{words(rng, 30 + rng.randrange(60))}</p>\n")
    parts.append("</body>\n</html>\n")
    return "".join(parts)


def package(items: int) -> str:
    """An OPF file, the way a book lists what it holds."""
    lines = ['<?xml version="1.0" encoding="UTF-8"?>',
             '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="uid">',
             '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>A &amp; B</dc:title>'
             '<dc:identifier id="uid">urn:uuid:0</dc:identifier><meta property="dcterms:modified">2026</meta></metadata>',
             "<manifest>"]
    lines += [f'<item id="c{n}" href="text/chapter%20{n}.xhtml" media-type="application/xhtml+xml"/>'
              for n in range(items)]
    lines += ["</manifest>", '<spine toc="ncx">'] + [f'<itemref idref="c{n}"/>' for n in range(items)]
    lines += ["</spine>", "</package>", ""]
    return "\n".join(lines)


def documents() -> dict[str, bytes]:
    """The documents that are XML, by file name."""
    long_tag = '<p><img alt="' + "long " * 900 + '" src="data:image/png;base64,' + "QUJD" * 1200 + '"/></p>'
    deep = "".join(f"<d{n % 7}>" for n in range(300)) + "x" + "".join(f"</d{n % 7}>" for n in reversed(range(300)))
    made = {
        "short.xhtml": chapter(1, 3).encode(),
        "chapter.xhtml": chapter(2, 400).encode(),
        "content.opf": package(250).encode(),
        "bom.xml": b"\xef\xbb\xbf" + chapter(3, 5).encode(),
        "utf16-le.xml": b"\xff\xfe" + ("<a t=\"café\">" + "文 — \U0001F600 " * 500 + "</a>").encode("utf-16-le"),
        "utf16-be.xml": b"\xfe\xff" + ("<a t=\"café\">" + "文 — \U0001F600 " * 500 + "</a>").encode("utf-16-be"),
        "latin1.xml": ('<?xml version="1.0" encoding="ISO-8859-1"?><a t="café">naïve ' + "é" * 3000
                       + "</a>").encode("latin-1"),
        "long-tag.xhtml": (XHTML_DOCTYPE + "<html><body>" + long_tag + "</body></html>").encode(),
        "deep.xml": deep.encode(),
        "no-doctype.xhtml": chapter(4, 30).replace(XHTML_DOCTYPE, "").replace("&nbsp;", "&#160;")
                                          .replace("&mdash;", "&#8212;").replace("&hellip;", "&#8230;").encode(),
        "crlf.xml": chapter(5, 40).replace("\n", "\r\n").encode(),
        "empty-root.xml": b"<a/>",
        "one-long-line.xhtml": chapter(6, 300).replace("\n", " ").encode(),
    }
    return made


def bad_documents() -> dict[str, bytes]:
    """Documents that are not XML, each in its own way."""
    good = chapter(7, 20)
    return {
        "bad-mismatch.xml": b"<a><b>text</c></a>",
        "bad-cut-short.xhtml": good[: len(good) // 2].encode(),
        "bad-two-roots.xml": b"<a/><b/>",
        "bad-not-xml.xml": b"just some words, and a < sign",
        "bad-empty.xml": b"",
        "bad-utf8.xml": b"<a>bad \xc3\x28 bytes</a>",
        "bad-entity-no-dtd.xhtml": b"<html><p>one&nbsp;two</p></html>",
        "bad-duplicate.xml": b'<a x="1" x="2"/>',
    }


def broken_documents() -> dict[str, tuple[bytes, bytes]]:
    """Chapters that are XML, each with a copy broken in ways that the parser repairs back, by file name."""
    def plain(seed: int, paragraphs: int) -> str:
        return (chapter(seed, paragraphs).replace(XHTML_DOCTYPE, "").replace("&nbsp;", "&#160;")
                .replace("&mdash;", "&#8212;").replace("&hellip;", "&#8230;"))

    def broken(seed: int, paragraphs: int, *changes: tuple[str, str], both: tuple[str, str] = ("", ""),
               cut: str = "") -> tuple[bytes, bytes]:
        good = plain(seed, paragraphs).replace(*both) if both[0] else plain(seed, paragraphs)
        bad = good
        for old, new in changes:
            expect(old in bad, f"the chapter of seed {seed} has no {old!r} to break, so the test is wrong")
            bad = bad.replace(old, new)
        if cut:
            expect(bad.endswith(cut), f"the chapter of seed {seed} does not end {cut!r}, so the test is wrong")
            bad = bad[: -len(cut)]
        return good.encode(), bad.encode()

    return {
        "repair-empty-elements.xhtml": broken(10, 40, ("<br/>", "<br>"), ('"/>', '">')),
        "repair-out-of-turn.xhtml": broken(11, 40, ("</b></i>", "</i></b>"), ("</p>", "</P>"),
                                           ("</h2>", "</h2></em>")),
        "repair-html-names.xhtml": broken(12, 40, ("&#160;", "&nbsp;"), ("&#8212;", "&mdash;"),
                                          ("&#169;", "&copy;")),
        "repair-ampersands.xhtml": broken(13, 40, ("&amp;", "&"), ("&lt;", "<"), both=("&lt;", "&lt;1")),
        "repair-quotes.xhtml": broken(14, 40, ('class="first"', "class=first"), ("id='c1'", "id=c1")),
        "repair-comments.xhtml": broken(15, 40, ("a comment,", "a -- comment,")),
        "repair-after-the-root.xhtml": broken(16, 20, ("</html>\n", "</html>\n<p>more</p>\x01</body>")),
        "repair-control-characters.xhtml": broken(17, 40, ("the", "\x0bthe\x1f")),
        "repair-left-open.xhtml": broken(18, 40, cut="</html>\n"),
        "repair-semicolons.xhtml": broken(19, 40, ("&#169; ", "&#169 "), ("&#x2014; ", "&#x2014 "),
                                          ("&#8212;", "&#8212")),
    }


def events_of(tool: str, path: Path, *options: str) -> subprocess.CompletedProcess:
    return subprocess.run([tool, "events", str(path), *options], capture_output=True, check=False)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        good = documents()
        bad = bad_documents()
        events = 0
        for name, data in good.items():
            path = work / name
            path.write_bytes(data)
            well_formed, expected = expat_events(data)
            expect(well_formed, f"{name}: Python's expat rejects it as XML, so the test is wrong")
            result = events_of(tool, path)
            expect(result.returncode == 0,
                   f"{name}: bn-xml exited with {result.returncode} and printed {result.stderr!r}")
            got = result.stdout.decode("utf-8").split("\n")
            expect(got[-1] == "", f"{name}: bn-xml's output does not end with a newline")
            got.pop()
            for number, (mine, theirs) in enumerate(zip(got, expected)):
                expect(mine == theirs, f"{name}: event {number + 1} is {mine!r}, Python's expat has {theirs!r}")
            expect(len(got) == len(expected), f"{name}: {len(got)} events, Python's expat has {len(expected)}")
            expect(f"{len(expected)} events, checksum {checksum(expected):08x}, ".encode() in result.stderr,
                   f"{name}: bn-xml printed the summary {result.stderr!r}")
            events += len(got)

        # bn-xml rejects what is not XML, and still reports the events before the error.
        for name, data in bad.items():
            path = work / name
            path.write_bytes(data)
            well_formed, expected = expat_events(data)
            expect(not well_formed, f"{name}: Python's expat accepts it as XML, so the test is wrong")
            result = events_of(tool, path)
            expect(result.returncode == 1 and b"not well-formed at line " in result.stderr,
                   f"{name}: bn-xml exited with {result.returncode} and printed {result.stderr!r}")
            got = result.stdout.decode("utf-8", "replace").split("\n")[:-1]
            expect(got == expected, f"{name}: before the error bn-xml reports {got!r}, and Python's expat {expected!r}")

        # Repaired, a broken chapter reads as it did before it was broken, and
        # a chapter that is XML has nothing to repair.
        for name, (good_data, bad_data) in broken_documents().items():
            path = work / name
            path.write_bytes(bad_data)
            well_formed, expected = expat_events(good_data)
            expect(well_formed, f"{name}: Python's expat rejects the chapter before it was broken, so the test is wrong")
            expect(not expat_events(bad_data)[0], f"{name}: Python's expat accepts the broken chapter, so the test is wrong")
            result = events_of(tool, path, "--repair")
            expect(result.returncode == 0,
                   f"{name}: bn-xml --repair exited with {result.returncode} and printed {result.stderr!r}")
            got = result.stdout.decode("utf-8").split("\n")[:-1]
            for number, (mine, theirs) in enumerate(zip(got, expected)):
                expect(mine == theirs, f"{name}: event {number + 1} is {mine!r}, Python's expat has {theirs!r}")
            expect(len(got) == len(expected), f"{name}: {len(got)} events, Python's expat has {len(expected)}")
            expect(b" mistakes repaired" in result.stderr, f"{name}: bn-xml reports no repairs: {result.stderr!r}")
            good_path = work / ("good-" + name)
            good_path.write_bytes(good_data)
            result = events_of(tool, good_path, "--repair")
            expect(result.returncode == 0 and b"repaired" not in result.stderr
                   and result.stdout.decode("utf-8").split("\n")[:-1] == expected,
                   f"{name}: bn-xml --repair changes the chapter before it was broken: {result.stderr!r}")

        # The same parser in little memory: enough for an ordinary chapter.
        # It has no room for a tag of 9 KB, and shortens the tag: with 16 KB,
        # to 928 bytes, and each of its values to a third of that. Everything
        # else arrives as Python's expat reports it.
        result = events_of(tool, work / "chapter.xhtml", "--memory", "16384")
        expect(result.returncode == 0 and b"shortened" not in result.stderr,
               f"bn-xml fails or shortens a token in a chapter in 16 KB: {result.stderr!r}")
        result = events_of(tool, work / "long-tag.xhtml", "--memory", "16384")
        expect(result.returncode == 0 and b": 1 tokens shortened to the 928 bytes" in result.stderr,
               f"bn-xml does not report shortening the long tag to 928 bytes in 16 KB: {result.stderr!r}")
        expected = expat_events(good["long-tag.xhtml"])[1]
        expect(sum(1 for line in expected if len(line) > 4000) == 2, "the long tag should have two long values")
        expected = [line[:len(line.split(" ")[0]) + 1 + 309] if line.startswith("A") else line for line in expected]
        got = result.stdout.decode("utf-8", "replace").split("\n")[:-1]
        expect(got == expected, f"a long tag in 16 KB: bn-xml reports {got!r}, expected {expected!r}")
        result = events_of(tool, work / "deep.xml", "--memory", "12288")
        expect(result.returncode == 1 and b"no memory" in result.stderr,
               f"bn-xml does not report no memory for 300 levels in 12 KB: {result.stderr!r}")
        expect(events_of(tool, work / "no-such-file.xml").returncode == 1, "bn-xml should reject a missing file")

        # In an EPUB: read out of the ZIP file, inflated and parsed in one go.
        book = work / "book.epub"
        with zipfile.ZipFile(book, "w") as archive:
            archive.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
            archive.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="OEBPS/content.opf"/>'
                             "</rootfiles></container>", zipfile.ZIP_DEFLATED)
            for name, data in good.items():
                archive.writestr("OEBPS/" + name, data, zipfile.ZIP_DEFLATED if len(name) % 2 else zipfile.ZIP_STORED)
            archive.writestr("OEBPS/Capitals.XHTML", chapter(8, 10), zipfile.ZIP_DEFLATED)
            archive.writestr("OEBPS/images/cover.jpg", b"\xff\xd8 not XML and not looked at")
            archive.writestr("OEBPS/style.css", "p { margin: 0 }")
        result = subprocess.run([tool, "book", str(book)], capture_output=True, check=False)
        expect(result.returncode == 0,
               f"book.epub: bn-xml exited with {result.returncode} and printed {result.stdout!r}")
        lines = result.stdout.decode("utf-8").splitlines()
        said = {}
        for line in lines[:-1]:
            how, crc, count, _memory, _line, name = line.split(None, 5)
            said[name] = (how, int(crc, 16), int(count))
        with zipfile.ZipFile(book) as archive:
            wanted = [info for info in archive.infolist()
                      if info.filename.lower().endswith((".xhtml", ".html", ".htm", ".xml", ".opf", ".ncx"))]
            expect(len(wanted) == len(good) + 2 and set(said) == {info.filename for info in wanted},
                   f"book.epub: bn-xml parsed the documents {sorted(said)}")
            for info in wanted:
                _, expected = expat_events(archive.read(info))
                expect(said[info.filename] == ("ok", checksum(expected), len(expected)),
                       f"book.epub: {info.filename}: bn-xml reports {said[info.filename]}, "
                       f"and Python's expat ok, {checksum(expected):08x}, {len(expected)}")
            # And all of them run together, which is what a device's book check reports.
            everything: list[str] = []
            for info in wanted:
                everything += expat_events(archive.read(info))[1]
        expect(lines[-1].startswith(f"{len(wanted)} documents, 0 failed; {len(everything)} events, "
                                    f"checksum of all {checksum(everything):08x}; "),
               f"book.epub: bn-xml printed an unexpected last line: {lines[-1]!r}")

        # The bytes of all the documents, which the last line reports too.
        whole = sum(info.file_size for info in wanted)
        expect(f"; {whole} bytes of XML in " in lines[-1] and "tokens shortened" not in lines[-1] and
               "not opened" not in lines[-1], f"book.epub: bn-xml should report {whole} bytes of XML: {lines[-1]!r}")

        # An EPUB with a document that bn-xml cannot open, since it does not know how the document is compressed; one in
        # which the parser stops at the first tag, a long way before the end; and one with a tag too long for the memory.
        with zipfile.ZipFile(work / "odd.epub", "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("packed.xhtml", good["short.xhtml"], zipfile.ZIP_BZIP2)
            archive.writestr("stops.xhtml", b"<a></b>" + b"x" * 200_000)
            archive.writestr("long.xhtml", b'<a b="' + b"x" * 50_000 + b'"/>')
        result = subprocess.run([tool, "book", str(work / "odd.epub"), "--memory", "32768"], capture_output=True, check=False)
        lines = result.stdout.decode("utf-8").splitlines()
        expect(result.returncode == 1 and len(lines) == 4 and lines[0].startswith("unreadable ") and
               lines[0].endswith(" packed.xhtml") and lines[1].startswith("not-well-formed ") and lines[2].startswith("ok "),
               f"odd.epub: bn-xml exited with {result.returncode} and printed {result.stdout!r}")
        last = re.fullmatch(r"2 documents, 1 failed; \d+ events, checksum of all [0-9a-f]{8}; (\d+) bytes of XML in [\d.]+ ms; "
                            r"most memory used by one: \d+; tokens shortened: 1; not opened: 1", lines[3])
        expect(last is not None and len(b'<a b=""/>') + 50_000 < int(last[1]) <= len(b'<a b=""/>') + 50_000 + 4_096,
               f"odd.epub: bn-xml printed an unexpected last line: {lines[3]!r}")

        # A file that cannot be opened is a failure by itself.
        with zipfile.ZipFile(work / "packed.epub", "w", zipfile.ZIP_BZIP2) as archive:
            archive.writestr("packed.xhtml", good["short.xhtml"])
        result = subprocess.run([tool, "book", str(work / "packed.epub")], capture_output=True, check=False)
        expect(result.returncode == 1 and b"\n0 documents, 0 failed; " in result.stdout and
               result.stdout.endswith(b"; not opened: 1\n"),
               f"packed.epub: bn-xml exited with {result.returncode} and printed {result.stdout!r}")

        # And an EPUB with a document in it that is not XML.
        with zipfile.ZipFile(work / "bad.epub", "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("good.xhtml", good["short.xhtml"])
            archive.writestr("bad.xhtml", bad["bad-cut-short.xhtml"])
            archive.writestr("also-good.opf", good["content.opf"])
        result = subprocess.run([tool, "book", str(work / "bad.epub")], capture_output=True, check=False)
        lines = result.stdout.decode("utf-8").splitlines()
        expect(result.returncode == 1 and lines[-1].startswith("3 documents, 1 failed; "),
               f"bad.epub: bn-xml exited with {result.returncode} and printed {result.stdout!r}")
        expect(lines[1].startswith("not-well-formed ") and lines[1].endswith(" bad.xhtml"),
               f"bad.epub: bn-xml does not report bad.xhtml as not well-formed: {lines[1]!r}")
        expect(lines[0].startswith("ok ") and lines[2].startswith("ok "),
               f"bad.epub: bn-xml does not report the other documents as ok: {lines!r}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"{len(good)} documents, {events} events: bn-xml agrees with Python's expat about all of them; "
          f"it rejects {len(bad)} that are not XML")
    return 0


if __name__ == "__main__":
    sys.exit(main())
