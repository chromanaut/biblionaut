"""A second way of finding the style sheets that each document of a book asks for (epub/document_sheets.h).

It parses a document's head with Python's expat, judges its links and its
`<style>` elements by the rules that epub/document_sheets.h states, follows
each link recursively, reading a sheet's imports with the second CSS parser
(css.py), and keeps every name whole. It also computes the checksum of the
sheets that the documents are given (epub/sheets_digest.h) from its own
result.

It does not compute what the firmware's code leaves out for lack of room (a
sheet or an import beyond what it keeps, `NOT_WORKED_OUT`).
"""

from __future__ import annotations

import zlib
from collections import Counter
from collections.abc import Callable, Iterable
from urllib.parse import unquote_to_bytes
from xml.parsers import expat

from . import css, css_cascade
from .package import folded

# The limits that epub/document_sheets.h sets.
MAX_LINKS = 8
MAX_DEPTH = 4
STYLE_BYTES = 4096
MAX_PATH = 512
MAX_PART = 256
OWN_STYLE = b"<style>"

# The kinds of things left out, by the names that the tool uses for them, in
# the tool's order.
KINDS = ("link for another medium", "link to a file not in the book", "link over the limit",
         "import of a file not in the book", "import too deep", "circular import",
         "import over the limit", "sheet over the limit", "sheet read only in part",
         "style for another medium", "style too long", "import in a style", "head read only in part")
# The kinds that report that the tool ran out of room, or that a file was
# damaged: this module does not compute them.
NOT_WORKED_OUT = ("import over the limit", "sheet over the limit", "sheet read only in part")


class Stop(Exception):
    """The head has ended: the rest of the document is not needed."""


def resolved(base: bytes, reference: str) -> bytes | None:
    """The book's file that a reference names, resolved from the folder `base`; None if it names none."""
    for mark in "#?":
        reference = reference.split(mark, 1)[0]
    if not reference or reference.startswith("//"):
        return None
    for at, ch in enumerate(reference):
        letter = "a" <= ch <= "z" or "A" <= ch <= "Z"
        other = "0" <= ch <= "9" or ch in "+-."
        if ch == ":":
            if at > 0:
                return None
            break
        if not letter and (at == 0 or not other):
            break
    parts = [] if reference.startswith("/") else [part for part in base.split(b"/") if part]
    for raw in reference.split("/"):
        part = unquote_to_bytes(raw)
        if "%" in raw and len(part) > MAX_PART:
            return None
        if part in (b"", b"."):
            continue
        if part == b"..":
            if parts:
                parts.pop()
            continue
        parts.append(part)
    path = b"/".join(parts)
    return path if path and len(path) <= MAX_PATH else None


def folder_of(name: bytes) -> bytes:
    return name.rpartition(b"/")[0]


def words(text: str) -> list[str]:
    """The words of an attribute, separated by HTML's white space, in lower case."""
    for space in css.SPACE[1:]:
        text = text.replace(space, " ")
    return [css.lower(word) for word in text.split(" ") if word]


def is_css(kind: str) -> bool:
    """Whether a `type` names CSS, or is empty."""
    return css.lower(kind.strip(css.SPACE)) in ("", "text/css")


def head_of(document: bytes) -> tuple[list[dict[str, str]], list[dict], bool]:
    """A document's `link` elements (their attributes) and its `<style>` elements, as far as `<body>`, and
    whether the head could be read through."""
    links: list[dict[str, str]] = []
    styles: list[dict] = []
    state = {"root": False, "style": 0}

    def start(name: str, attributes: dict[str, str]) -> None:
        if state["style"]:
            state["style"] += 1
            return
        local = css.lower(name.rpartition(":")[2])
        if not state["root"]:
            state["root"] = True
            if local != "html":
                raise Stop  # Not HTML: it has no head.
            return
        if local == "body":
            raise Stop
        if local == "link":
            links.append(attributes)
        elif local == "style":
            state["style"] = 1
            styles.append({"type": attributes.get("type", ""), "media": attributes.get("media", ""), "text": [],
                           "closed": False})

    def end(name: str) -> None:
        if state["style"]:
            state["style"] -= 1
            if not state["style"]:
                styles[-1]["closed"] = True

    def text(piece: str) -> None:
        if state["style"]:
            styles[-1]["text"].append(piece)

    parser = expat.ParserCreate()
    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.CharacterDataHandler = text
    through = True
    try:
        parser.Parse(document, True)
    except Stop:
        pass
    except expat.ExpatError:
        through = False
    return links, styles, through


def imports_of(sheet: bytes) -> list[str]:
    """The sheets a sheet imports, as it writes them."""
    return [css_cascade.unescaped(line[2:].decode("utf-8", "replace")) for line in css.read_css(sheet)
            if line.startswith(b"I ")]


class Book:
    """The sheets that a book's documents are given, computed from its files: `files` holds their names, and `read`
    returns the bytes of one by its name there.

    A path names a file in any case of its ASCII letters, and a sheet has the path that named it first in the book.
    So the book's documents must be asked about in the order in which the tool goes through them."""

    def __init__(self, files: Iterable[bytes], read: Callable[[bytes], bytes], style_bytes: int = STYLE_BYTES):
        self.files: dict[bytes, bytes] = {}  # Each file's name, by its name folded().
        for name in files:
            self.files.setdefault(folded(name), name)
        self.read = read
        self.style_bytes = style_bytes
        self.imports: dict[bytes, list[bytes | None]] = {}
        self.named: dict[bytes, bytes] = {}  # The path that named each sheet first, by that path folded().

    def contents(self, path: bytes) -> bytes:
        """The bytes of the file that a path names."""
        return self.read(self.files[folded(path)])

    def known(self, path: bytes) -> bytes:
        """The path that named a sheet first, for any path that names it."""
        return self.named.setdefault(folded(path), path)

    def imports_from(self, sheet: bytes) -> list[bytes | None]:
        """The sheets that a sheet imports; None for each import that names no file of the book."""
        # A sheet's imports are the same however often the walk reaches it.
        if sheet not in self.imports:
            paths = [resolved(folder_of(sheet), url) for url in imports_of(self.contents(sheet))]
            self.imports[sheet] = [None if path is None else self.known(path) for path in paths]
        return self.imports[sheet]

    def sheets_of(self, name: bytes) -> tuple[list[bytes], Counter, list[bytes]]:
        """The document's list (OWN_STYLE for its own rules), what was left out by kind, and the text of each
        `<style>` that is read."""
        left: Counter = Counter()
        links, styles, through = head_of(self.contents(name))
        if not through:
            left["head read only in part"] += 1

        followed: list[bytes] = []
        for attributes in links:
            if "href" not in attributes:
                continue
            rel = words(attributes.get("rel", ""))
            if "stylesheet" not in rel or "alternate" in rel or not is_css(attributes.get("type", "")):
                continue
            if not css.media_applies(attributes.get("media", "")):
                left["link for another medium"] += 1
                continue
            path = resolved(folder_of(name), attributes["href"])
            if path is None:
                left["link to a file not in the book"] += 1
            elif len(followed) == MAX_LINKS:
                left["link over the limit"] += 1
            else:
                followed.append(self.known(path))

        listed: list[bytes] = []
        nearest: dict[bytes, tuple[bytes, ...]] = {}  # The last of the shortest chains to each sheet, itself included.

        def why_not(sheet: bytes | None, chain: tuple[bytes, ...]) -> str | None:
            """Why the list leaves out an import of the last sheet of a chain; None if it does not."""
            if len(chain) > MAX_DEPTH:
                return "import too deep"
            if sheet is not None and sheet in chain:
                return "circular import"
            if sheet is None or folded(sheet) not in self.files:
                return "import of a file not in the book"
            return None

        def give(sheet: bytes, within: tuple[bytes, ...]) -> None:
            chain = within + (sheet,)
            if sheet not in nearest or len(chain) <= len(nearest[sheet]):
                nearest[sheet] = chain
            for imported in self.imports_from(sheet):
                if imported is not None and why_not(imported, chain) is None:
                    give(imported, chain)
            # A sheet named earlier counts where it is named last.
            if sheet in listed:
                listed.remove(sheet)
            listed.append(sheet)

        for path in followed:
            if folded(path) in self.files:
                give(path, ())
            else:
                left["link to a file not in the book"] += 1
        # An import counts once, however many chains lead to the sheet that names it.
        for sheet, chain in nearest.items():
            for why in (why_not(imported, chain) for imported in self.imports_from(sheet)):
                if why is not None:
                    left[why] += 1

        own: list[bytes] = []
        used = 0
        for style in styles:
            if not is_css(style["type"]):
                continue
            if not css.media_applies(style["media"]):
                left["style for another medium"] += 1
                continue
            text = "".join(style["text"]).encode("utf-8")
            if not style["closed"] or not text:
                continue
            if used + len(text) + 1 > self.style_bytes:
                left["style too long"] += 1
                continue
            used += len(text) + 1
            own.append(text)
            left["import in a style"] += len(imports_of(text))
        if own:
            listed.append(OWN_STYLE)
        return listed, +left, own


def digest_of(found: list[tuple[bytes, list[bytes] | None, Counter]]) -> int:
    """The checksum epub/sheets_digest.h describes, of documents in their order: each with its list (or None for
    one that could not be opened) and what was left out for it."""
    lines = b""
    for name, listed, left in found:
        lines += b"D " + name + b"\n"
        if listed is None:
            lines += b"N\n"
            continue
        for sheet in listed:
            lines += b"S " + sheet + b"\n"
        for kind in KINDS:
            if left[kind]:
                lines += f"X {kind} {left[kind]}\n".encode()
    return zlib.crc32(lines)
