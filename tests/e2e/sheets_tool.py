#!/usr/bin/env python3
"""End-to-end check of `bn-css sheets` and `bn-css document`, run by CTest.

The tool finds, for each document of a book, the style sheets that the
document asks for, with the code that the firmware finds them with
(epub/document_sheets.h). This test generates books, and compares what the
tool finds in each with what a second implementation finds
(reference/sheets.py), which shares none of its code: each document's list
of sheets, line for line, and how many things of each kind were left out.
For some documents it also applies the rules: it compares `bn-css document`
with the Python cascade (reference/css_cascade.py), given the sheets that
the second implementation found.

The test also compares the tool's checksum of the sheets that the
documents were given (epub/sheets_digest.h) with the second
implementation's. And it gives each book a package, with a spine
that lists the documents in a different order from the ZIP file's, leaves
some out and names one that does not exist: `bn-css sheets --spine` must
go through those documents in that order, whether it opens each from the
position that the package records or finds it by its name.

The second implementation does not compute what the tool leaves out for
lack of room (a sheet or an import beyond what it keeps). The books
generated here stay within those limits, and tools/check-books.py, which
makes the same comparison on real books, skips a book where the tool
reports that it ran out of room.

usage: sheets_tool.py BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import subprocess
import sys
import zipfile
from collections import Counter
from pathlib import Path
from urllib.parse import quote
from xml.parsers import expat

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from reference.css import checksum, known_families  # noqa: E402  (found through the path set just above)
from reference.css_cascade import cascade_lines, unescaped  # noqa: E402
from reference.sheets import NOT_WORKED_OUT, OWN_STYLE, STYLE_BYTES, Book, digest_of  # noqa: E402
from support import Failure, expect  # noqa: E402


def said_by(tool: str, book: Path, *options: str) -> tuple[dict[bytes, list[bytes]], Counter, dict[str, int]] | str:
    """What `bn-css sheets --dropped` reports for a book: each document's list, how many things of each kind were
    left out, and its other figures; or, as text, why it could not report them. The function passes `options` to the
    tool as well."""
    result = subprocess.run([tool, "sheets", str(book), "--dropped", *options], capture_output=True, check=False)
    lines = result.stdout.split(b"\n")[:-1]
    if result.returncode != 0 or len(lines) < 4 or not lines[-4].startswith(b"sheets_documents="):
        return f"exited with {result.returncode}, and its last lines are {lines[-4:]!r}: {result.stderr[-120:]!r}"
    lists: dict[bytes, list[bytes]] = {}
    told: Counter = Counter()
    document = b""
    for line in lines[:-4]:
        mark, _, rest = line.partition(b" ")
        if mark == b"D":
            document = unescaped(rest.decode("utf-8", "surrogateescape")).encode("utf-8", "surrogateescape")
            lists[document] = []
        elif mark == b"S":
            lists[document].append(unescaped(rest.decode("utf-8", "surrogateescape"))
                                   .encode("utf-8", "surrogateescape"))
        elif mark == b"X":
            told[rest.partition(b": ")[0].decode("utf-8", "replace")] += 1
    # Its figures: decimal numbers, except the checksum, which is in hexadecimal.
    figures = {key: int(value, 16 if key == "sheets_checksum" else 10)
               for line in (lines[-4], lines[-3], lines[-1])
               for key, value in (item.split("=") for item in line.decode().split())}
    kinds = {key.replace("_", " "): int(value)
             for key, value in (item.split("=") for item in lines[-2].decode().split()[1:])}
    left = Counter({kind: count for kind, count in kinds.items() if count})
    if left != told:
        return f"its counts are {dict(left)} and its lines of what was left out come to {dict(told)}"
    return lists, left, figures


# ---- What the test makes.

def page(head: str, body: str = "<p>Text.</p>") -> bytes:
    return (f"<?xml version='1.0' encoding='utf-8'?>\n<html xmlns='http://www.w3.org/1999/xhtml'><head>"
            f"<title>A page</title>{head}</head><body>{body}</body></html>").encode()


def link(href: str, more: str = "") -> str:
    return f"<link rel='stylesheet' type='text/css' href='{href}' {more}/>"


RULE = b"p { text-indent: 1em; margin: 0 } h1 + p, p.first { text-indent: 0 }\n"


def written_books() -> dict[str, dict[bytes, bytes]]:
    """Books that each try one thing, by name: a book is its files."""
    books: dict[str, dict[bytes, bytes]] = {}
    books["links in order, from the document's folder"] = {
        b"OEBPS/text/one.xhtml": page(link("../css/b.css") + link("a.css") + link("/top.css#x")),
        b"OEBPS/text/two.xhtml": page(link("a.css") + link("../css/b.css")),
        b"OEBPS/css/b.css": RULE, b"OEBPS/text/a.css": b"p.first { margin-left: 2em }", b"top.css": RULE,
    }
    books["which links count"] = {
        b"page.xhtml": page("<link rel='StyleSheet' href='caps.css'/><link rel='alternate stylesheet' href='n.css'/>"
                            "<link rel='stylesheet\talternate' href='n.css'/><link rel='icon' href='i.css'/>"
                            "<link href='norel.css'/><link rel='stylesheet'/>"
                            "<link rel='stylesheet' type=' TEXT/CSS ' href='typed.css'/>"
                            "<link rel='stylesheet' type='application/vnd.adobe-page-template+xml' href='t.xpgt'/>"
                            "<link rel=' author  stylesheet ' href='words.css'/>"
                            "<x:link xmlns:x='http://www.w3.org/1999/xhtml' rel='stylesheet' href='prefixed.css'/>"),
        **{name: RULE for name in (b"caps.css", b"n.css", b"i.css", b"norel.css", b"typed.css", b"t.xpgt",
                                   b"words.css", b"prefixed.css")},
    }
    books["media"] = {
        b"page.xhtml": page(link("kindle.css", "media='amzn-mobi'") + link("all.css", "media='all'") +
                            link("screen.css", "media='screen'") + link("others.css", "media='not amzn-mobi'") +
                            link("newer.css", "media='(min-device-width: 0px)'") + link("speech.css", "media='speech'") +
                            "<style media='print'>p { margin: 0 }</style><style media='screen'>p { margin: 1em }</style>"),
        **{name: RULE for name in (b"kindle.css", b"all.css", b"screen.css", b"others.css", b"newer.css", b"speech.css")},
    }
    books["links to no file, and too many links"] = {
        b"page.xhtml": page(link("https://example.org/a.css") + link("gone.css") + link("") +
                            "".join(link(f"s{i}.css") for i in range(11))),
        b"again.xhtml": page(link("gone.css") + link("s0.css")),
        **{f"s{i}.css".encode(): RULE for i in range(11)},
    }
    books["imports, their order, their folders and their media"] = {
        b"page.xhtml": page(link("css/a.css") + link("z.css")),
        b"css/a.css": b"@import 'b.css'; @import url(more/c.css); @import 'print.css' print; " + RULE,
        b"css/b.css": b"@import \"../d.css\"; @import 'gone.css'; @import url(http://example.org/f.css); " + RULE,
        b"css/more/c.css": RULE, b"d.css": RULE, b"z.css": RULE, b"css/print.css": RULE,
    }
    books["imports too deep, and round in a ring"] = {
        b"page.xhtml": page(link("s0.css") + link("ring.css") + link("self.css")),
        b"deep.xhtml": page(link("s4.css")),
        **{f"s{i}.css".encode(): f"@import 's{i + 1}.css'; ".encode() + RULE for i in range(7)},
        b"ring.css": b"@import 'gnir.css'; " + RULE, b"gnir.css": b"@import 'ring.css'; " + RULE,
        b"self.css": b"@import 'self.css'; " + RULE,
    }
    books["a sheet named twice"] = {
        b"links.xhtml": page(link("a.css") + link("b.css") + link("a.css")),
        b"imports.xhtml": page(link("c.css") + link("d.css")),
        b"a.css": RULE, b"b.css": RULE, b"shared.css": b"p { text-indent: 3em }",
        b"c.css": b"@import 'shared.css'; p { text-indent: 1em }", b"d.css": b"@import 'shared.css'; h1 { margin: 0 }",
    }
    # The book names its sheets in other cases than the ZIP file does, and the same sheet in several cases: one
    # sheet, known by the path that named it first. Letters beyond ASCII, and characters that are not letters,
    # must be the same.
    books["a sheet named in other cases"] = {
        b"OEBPS/one.xhtml": page(link("Css/Main.css") + link("css/other.css"), "<p class='first'>Text.</p>"),
        b"OEBPS/two.xhtml": page(link("css/MAIN.css") + link("../oebps/css/Other.CSS") + link("CSS/main.css")),
        b"OEBPS/three.xhtml": page(link("css/\u00c9t\u00e9.css") + link("css/x{1}.css") + link("css/X[1].css")),
        b"OEBPS/css/main.css": RULE, "OEBPS/css/\u00e9t\u00e9.css".encode(): RULE, b"OEBPS/css/x[1].css": RULE,
        b"OEBPS/css/other.css": b"@import 'main.CSS'; @import 'OTHER.css'; p.first { margin-left: 2em }",
    }
    long_style = "p.long { margin: 0 } " + " " * STYLE_BYTES
    books["a document's own style"] = {
        b"before.xhtml": page("<style type='text/css'>p { text-indent: 2em } h1 { font-weight: bold }</style>" + link("a.css")),
        b"plain.xhtml": page(link("a.css")),
        b"several.xhtml": page("<style>p { text-indent: 1em</style><style>h1 { font-weight: bold }</style>"
                               "<style type='text/x-other'>p { margin: 9em }</style><style></style>"),
        b"long.xhtml": page(f"<style>h1 {{ margin: 0 }}</style><style>{long_style}</style><style>h2 {{ margin: 0 }}</style>"),
        b"fits.xhtml": page("<style>" + " " * (STYLE_BYTES - 1) + "</style>"),
        b"over.xhtml": page("<style>" + " " * STYLE_BYTES + "</style>"),
        b"import.xhtml": page("<style>@import 'a.css'; p { text-indent: 1em }</style>"),
        b"comment.xhtml": page("<!--[if gte mso 9]><style>p { text-indent: 1em }</style><![endif]-->"),
        b"a.css": b"p { text-indent: 1em }",
    }
    books["the head and no more"] = {
        b"body.xhtml": page(link("a.css"), link("late.css") + "<style>p { margin: 0 }</style>" + "x" * 200000),
        b"page.svg.xhtml": (b"<svg xmlns='http://www.w3.org/2000/svg'><link rel='stylesheet' href='a.css'/>"
                            b"<style>p { margin: 0 }</style></svg>"),
        # Heads with a mistake that the parser does not repair, an attribute given twice: after a style that
        # counts, and inside one for another medium.
        b"broken.xhtml": ("<html><head>" + link("a.css") + "<style>p { margin: 0 }</style><meta charset='utf-8' "
                          "charset='x'/></head><body/></html>").encode(),
        b"cut.xhtml": ("<html><head>" + link("a.css") + "<style media='print'>p { margin: 0 }<i a='1' a='2'>"
                       ).encode(),
        b"nothing.xhtml": b"",
        b"text.xhtml": b"Not XML at all.",
        b"a.css": RULE, b"late.css": RULE,
    }
    return books


def random_book(rng: random.Random) -> dict[bytes, bytes]:
    files: dict[bytes, bytes] = {}
    sheets = rng.randrange(1, 10)
    for sheet in range(sheets):
        text = ""
        for _ in range(rng.randrange(1, 4) if rng.randrange(4) == 0 else 0):
            if rng.randrange(10) == 0:
                text += "@import 'http://example.org/y.css';"
            else:
                ending = "CSS" if rng.randrange(6) == 0 else "css"
                text += f"@import 's{rng.randrange(sheets + 1)}.{ending}'{' print' if rng.randrange(6) == 0 else ''};"
        text += f"p.s{sheet} {{ text-indent: {sheet}em }} h{1 + sheet % 3} {{ margin: {sheet}px }}"
        files[f"css/s{sheet}.css".encode()] = text.encode()
    for document in range(rng.randrange(1, 6)):
        head = ""
        for _ in range(rng.randrange(7)):
            kind = rng.randrange(10)
            if kind < 6:
                rel = rng.choice(["stylesheet"] * 3 + ["Stylesheet", "alternate stylesheet", "icon"])
                more = rng.choice([""] * 3 + ["type='text/css'", "media='screen'", "media='print'", "type='text/plain'",
                                              "media='(min-width: 1px)'"])
                folder = "Css" if rng.randrange(6) == 0 else "css"
                href = ("http://example.org/x.css" if rng.randrange(8) == 0 else
                        f"../{folder}/s{rng.randrange(sheets + 2)}.css")
                head += f"<link rel='{rel}' href='{href}' {more}/>"
            elif kind < 8:
                text = rng.choice(["p { text-indent: 1em }", "", "@import 's0.css'; h1 { font-weight: bold }",
                                   "p { margin: 0", "h2 { font-style: italic } p { text-indent: 0 }"])
                pad = " " * (rng.randrange(3000) if rng.randrange(3) == 0 else 0)
                head += f"<style{' media=' + chr(39) + 'print' + chr(39) if rng.randrange(5) == 0 else ''}>{text}{pad}</style>"
            elif kind == 8:
                head += "<meta name='x' content='y'/>"
            else:
                head += "<!-- a comment <style>p { margin: 0 }</style> -->"
        body = "".join(f"<p class='s{rng.randrange(sheets)}'>Text.</p>" for _ in range(rng.randrange(1, 6)))
        data = page(head, "<h1>A page</h1>" + body)
        if rng.randrange(10) == 0:
            # A mistake that the parser does not repair, an attribute given twice, before one of the tags.
            at = rng.choice([at for at in range(len(data)) if data[at] == ord("<")])
            data = data[:at] + b"<i a='1' a='2'/>" + data[at:]
        files[f"text/d{document}.xhtml".encode()] = data
    return files


def write_book(path: Path, files: dict[bytes, bytes], rng: random.Random) -> None:
    names = list(files)
    rng.shuffle(names)
    with zipfile.ZipFile(path, "w") as archive:
        for name in names:
            archive.writestr(zipfile.ZipInfo(name.decode()), files[name],
                             zipfile.ZIP_DEFLATED if rng.randrange(2) else zipfile.ZIP_STORED)


def documents_of(files: dict[bytes, bytes], path: Path) -> list[bytes]:
    """The book's documents, in the ZIP file's order: those that the tool goes through."""
    with zipfile.ZipFile(path) as archive:
        names = [info.filename.encode() for info in archive.infolist()]
    return [name for name in names if name.lower().endswith((b".xhtml", b".html", b".htm"))]


def with_a_package(files: dict[bytes, bytes], rng: random.Random) -> tuple[dict[bytes, bytes], list[bytes]]:
    """The book with a package: its documents in the manifest, and a spine that lists most of them in a shuffled
    order, plus one document that the book does not have. Returns the book and the spine's documents that the book
    has, in the spine's order."""
    documents = [name for name in files if name.lower().endswith((b".xhtml", b".html", b".htm"))]
    rng.shuffle(documents)
    spine = [name for name in documents if rng.randrange(5)] or documents[:1]
    manifest = "".join(f'<item id="d{number}" href="{quote(name)}" media-type="application/xhtml+xml"/>'
                       for number, name in enumerate(documents))
    manifest += '<item id="gone" href="no-such-chapter.xhtml" media-type="application/xhtml+xml"/>'
    refs = [f'<itemref idref="d{documents.index(name)}"/>' for name in spine]
    refs.insert(rng.randrange(len(refs) + 1), '<itemref idref="gone"/>')
    made = dict(files)
    made[b"META-INF/container.xml"] = (b'<container><rootfiles><rootfile full-path="content.opf" '
                                       b'media-type="application/oebps-package+xml"/></rootfiles></container>')
    made[b"content.opf"] = (f'<package xmlns="http://www.idpf.org/2007/opf"><metadata/><manifest>{manifest}</manifest>'
                            f'<spine>{"".join(refs)}</spine></package>').encode()
    return made, spine


def check_spine(tool: str, path: Path, files: dict[bytes, bytes], spine: list[bytes], what: str) -> int:
    """Compares what the tool finds when it goes through a book's spine with the Python implementation's result, in
    the spine's order. Returns how many documents it compared."""
    book = Book(files, files.__getitem__)
    found = [(name, *book.sheets_of(name)[:2]) for name in spine]
    by_place = said_by(tool, path, "--spine")
    by_name = said_by(tool, path, "--spine", "--by-name")
    for how, said in (("opened from their places", by_place), ("found by their names", by_name)):
        expect(not isinstance(said, str), f"{what}: bn-css sheets --spine, with the documents {how}, {said}")
        lists, left, figures = said
        expect(list(lists) == spine,
               f"{what}: {how}, bn-css lists {list(lists)}, but the spine's documents are {spine}")
        for name, listed, _ in found:
            expect(lists[name] == listed,
                   f"{what}: {how}, for {name!r} bn-css lists {lists[name]}; the second implementation lists {listed}")
        expect(left == sum((document_left for _, _, document_left in found), Counter()),
               f"{what}: {how}, bn-css reports these left out, by kind: {dict(left)}")
        expect(figures["sheets_checksum"] == digest_of(found),
               f"{what}: {how}, bn-css reports checksum {figures['sheets_checksum']:08x}; the second implementation's "
               f"lines have checksum {digest_of(found):08x}")
        expect(figures["sheets_documents"] == len(spine) and figures["sheets_absent"] == 1 and
               figures["sheets_unopened"] == 0, f"{what}: {how}, bn-css reports the figures {figures}")
    return len(spine)


def check_book(tool: str, path: Path, files: dict[bytes, bytes], what: str) -> tuple[int, int, int]:
    """Compares the tool's result with the Python implementation's for one book. Returns how many documents, sheets
    given and things left out there were."""
    said = said_by(tool, path)
    expect(not isinstance(said, str), f"{what}: bn-css sheets {said}")
    lists, left, figures = said
    book = Book(files, files.__getitem__)
    expected_left: Counter = Counter()
    given = 0
    names = documents_of(files, path)
    expect(list(lists) == names, f"{what}: bn-css lists {list(lists)}, but the book's documents are {names}")
    found = []
    for name in names:
        listed, document_left, own = book.sheets_of(name)
        expect(lists[name] == listed,
               f"{what}: for {name!r} bn-css lists {lists[name]}; the second implementation lists {listed}")
        expected_left += document_left
        given += len(listed)
        found.append((name, listed, document_left))

        # The rules applied, where the whole document is XML: the same
        # sheets in the same order, through the Python cascade.
        try:
            expat.ParserCreate().Parse(files[name], True)
        except expat.ExpatError:
            continue
        sheets = [book.contents(sheet) for sheet in listed if sheet != OWN_STYLE] + own
        lines, elements = cascade_lines(sheets, files[name], known_families(tool))
        result = subprocess.run([tool, "document", "--sum", str(path), name.decode()], capture_output=True, check=False)
        words_said = result.stdout.decode("utf-8", "replace").split()
        expect(result.returncode == 0 and len(words_said) > 3 and words_said[0] == "document",
               f"{what}: bn-css document {name!r} exited with {result.returncode}: {result.stderr[-200:]!r}")
        mine = (words_said[1], words_said[2], words_said[3])
        theirs = (f"{checksum(lines):08x}", f"elements={elements}", f"lines={len(lines)}")
        expect(mine == theirs,
               f"{what}: for {name!r} bn-css document --sum reports {mine}; the second implementation has {theirs}")
    expect(left == expected_left,
           f"{what}: bn-css reports these left out, by kind: {dict(left)}; the second implementation has "
           f"{dict(expected_left)}")
    expect(not any(left[kind] for kind in NOT_WORKED_OUT), f"{what}: bn-css ran out of room: {dict(left)}")
    expect(figures["sheets_documents"] == len(names) and figures["sheets_given"] == given and
           figures["sheets_unopened"] == 0 and figures["sheets_absent"] == 0 and
           figures["sheets_own"] == sum(1 for _, listed, _ in found if OWN_STYLE in listed),
           f"{what}: bn-css reports the figures {figures}")
    expect(figures["sheets_checksum"] == digest_of(found),
           f"{what}: bn-css reports checksum {figures['sheets_checksum']:08x}; the second implementation's lines have "
           f"checksum {digest_of(found):08x}")
    return len(names), given, sum(left.values())


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    work.mkdir(parents=True, exist_ok=True)
    rng = random.Random(20261124)
    documents = given = left = books = in_spines = 0
    try:
        made = list(written_books().items()) + [(f"book {seed} made at random", random_book(rng)) for seed in range(100)]
        for number, (what, files) in enumerate(made):
            path = work / f"book-{number}.zip"
            write_book(path, files, rng)
            counts = check_book(tool, path, files, what)
            documents += counts[0]
            given += counts[1]
            left += counts[2]
            books += 1
            # The same book with a package, walked in its spine's order.
            with_package, spine = with_a_package(files, rng)
            write_book(path, with_package, rng)
            in_spines += check_spine(tool, path, files, spine, what)
            path.unlink()
        expect(given > 150 and left > 100, f"the books were too plain: {given} sheets given and {left} things left out")
        expect(in_spines > 200, f"the spines were too short: {in_spines} documents in all")

        # A book with no package has no spine to walk.
        (work / "bare.zip").unlink(missing_ok=True)
        write_book(work / "bare.zip", {b"a.xhtml": page("")}, rng)
        bare = subprocess.run([tool, "sheets", str(work / "bare.zip"), "--spine"], capture_output=True, check=False)
        expect(bare.returncode == 1 and b"no container" in bare.stderr, f"a book with no package: {bare}")
        (work / "bare.zip").unlink()
        # And --by-name applies only to walking a spine.
        odd = subprocess.run([tool, "sheets", str(work / "bare.zip"), "--by-name"], capture_output=True, check=False)
        expect(odd.returncode == 2, f"--by-name without --spine: {odd}")

        # A book that is not there.
        missing = subprocess.run([tool, "sheets", str(work / "none.zip")], capture_output=True, check=False)
        expect(missing.returncode == 1 and b"cannot read" in missing.stderr, f"a missing book: {missing}")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"{books} books, {documents} documents: bn-css lists for each the sheets the second implementation lists, "
          f"{given} in all, with {left} things left out, the same of each kind; the rules applied produce the "
          f"same result; and {in_spines} documents of their spines, in reading order, get the same sheets again")
    return 0


if __name__ == "__main__":
    sys.exit(main())
