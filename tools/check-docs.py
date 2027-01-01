#!/usr/bin/env python3
"""Checks the repository's Markdown files and the comments in its C++ headers.

It fails if:

  - a Markdown file does not have one sentence per line;
  - a row of a table is too long;
  - a heading or a table cell begins with "What", "Which", or "Where";
  - a link leads to a file or a section that does not exist;
  - a Markdown file or a header's comment is over its size limit, and
    docs/size-exceptions does not list the file;
  - docs/README.md, or the table after "Where to start:" in CLAUDE.md,
    leaves out a document in docs/ or names one that does not exist.

docs/checks.md (Documents and header comments) explains these rules.

Usage: tools/check-docs.py [--fix] [FILE ...]
  With no FILE, checks every Markdown file and every C++ header that git
  tracks. Only then does it check that docs/README.md and CLAUDE.md list
  every document, and that docs/size-exceptions lists only files that need
  it. --fix rewrites the files that do not have one sentence per line, and
  fixes nothing else.
"""

from __future__ import annotations

import collections
import functools
import re
import subprocess
import sys
from collections.abc import Iterator
from pathlib import Path

FENCE = re.compile(r"^(\s*)(`{3,}|~{3,})")
TABLE = re.compile(r"^\s*\|")
HEADING = re.compile(r"^\s{0,3}#{1,6}(\s|$)")
HEADING_TEXT = re.compile(r"^\s{0,3}#{1,6}\s+(.*?)(?:\s+#+)?\s*$")
RULE = re.compile(r"^\s{0,3}([-*_=])(\s*\1){2,}\s*$")
UNDERLINE = re.compile(r"^\s{0,3}(=+|-+)\s*$")
HTML = re.compile(r"^\s{0,3}<(?![a-zA-Z][a-zA-Z0-9+.-]*:)(?![^>\s]*@)[a-zA-Z/!?]")
LINK_DEFINITION = re.compile(r"^\s{0,3}\[[^\]]+\]:\s")
ITEM = re.compile(r"^(\s*)([-*+]|\d{1,9}[.)])(\s+)(\S.*)$")
QUOTE = re.compile(r"^(\s{0,3}>\s?)(.*)$")

# The text that must not begin a line that the script creates when it splits a
# paragraph. Markdown would read such a line as a list item, a heading, or
# another element, and not as more of the paragraph.
NOT_A_START = re.compile(r"^([-*+](\s|$)|\d{1,9}[.)](\s|$)|#{1,6}(\s|$)|>|\||`{3}|~{3}|<|=+\s*$|-+\s*$|\[[^\]]*\]:)")
ENDS = ".?!"
CLOSERS = ")]\"'”’*_"
OPENERS = "`*_([\"'“‘"
LINK_ADDRESS = re.compile(r"\]\([^)]*\)")
# The address of a link, in Markdown or in an attribute of an HTML tag.
LINK = re.compile(r"""\]\(([^)]*)\)|\b(?:href|src|srcset)="([^"]*)\"""")
# An address with a protocol, such as https, which points outside the
# repository.
OUTSIDE = re.compile(r"[A-Za-z][A-Za-z0-9+.-]*:")

# The start of a heading or a table cell that is a clause, such as "What a page
# shows". Emphasis, a quotation mark, or a link can begin before the word.
CLAUSE = re.compile(r"[*_\[(\"'“‘]*(What|Which|Where)(?![a-z])", re.IGNORECASE)
CELL_BORDER = re.compile(r"(?<!\\)\|")

# The most characters in a row of a table, without the addresses of links.
MOST_IN_A_ROW = 300
# The most words in a Markdown file, as wc -w counts them.
MOST_WORDS = 4000
# The most lines in a comment in a C++ header.
MOST_COMMENT_LINES = 25
# The list of files that may be over MOST_WORDS or MOST_COMMENT_LINES.
EXCEPTIONS = "docs/size-exceptions"

# The index of the documentation, in docs/, which lists the others.
INDEX = "README.md"
# A document as the index links to it, and as CLAUDE.md's table names it.
INDEX_DOCUMENT = re.compile(r"\]\(([^)#\s/]+\.md)(?:#[^)]*)?\)")
CLAUDE_DOCUMENT = re.compile(r"`docs/([^`\s/]+\.md)`")


def code_spans(text: str) -> list[tuple[int, int]]:
    """Returns the positions of the code spans in a line of text, as CommonMark defines them."""
    spans = []
    i = 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text):
            i += 2
            continue
        if text[i] != "`":
            i += 1
            continue
        j = i
        while j < len(text) and text[j] == "`":
            j += 1
        run = j - i
        k = j
        close = -1
        while k < len(text):
            if text[k] == "`":
                m = k
                while m < len(text) and text[m] == "`":
                    m += 1
                if m - k == run:
                    close = m
                    break
                k = m
            else:
                k += 1
        if close < 0:
            i = j
            continue
        spans.append((i, close))
        i = close
    return spans


def sentences(text: str) -> list[str]:
    """Splits the text of a paragraph, given on one line, into its sentences.

    A sentence ends at a period, a question mark, or an exclamation mark, if a
    space and then something that can begin a sentence follow. Any closing
    brackets, quotation marks, and emphasis marks after the mark belong to the
    sentence. A sentence does not end inside code, after an initial (H. G.), or
    where Markdown would read the next line as something else, such as a list
    item.
    """
    spans = code_spans(text)
    pieces = []
    start = 0
    i = 0
    span = 0
    while i < len(text):
        while span < len(spans) and spans[span][1] <= i:
            span += 1
        if span < len(spans) and spans[span][0] <= i < spans[span][1]:
            i = spans[span][1]
            continue
        if text[i] not in ENDS:
            i += 1
            continue
        end = i + 1
        while end < len(text) and text[end] in CLOSERS:
            end += 1
        if end >= len(text) or text[end] != " ":
            i += 1
            continue
        nxt = end
        while nxt < len(text) and text[nxt] == " ":
            nxt += 1
        if nxt >= len(text):
            break
        word = re.search(r"(\S+)$", text[start : i + 1])
        initial = word is not None and re.fullmatch(r"\(?([A-Z]\.)+", word.group(1)) is not None
        follower = text[nxt]
        if (
            text[i] == "."
            and (initial or (i > 0 and text[i - 1] == "."))
            or not (follower.isupper() or follower.isdigit() or follower in OPENERS)
            or NOT_A_START.match(text[nxt:])
            or (text[i - 1] == "\\" if i > 0 else False)
        ):
            i = end
            continue
        pieces.append(text[start:end])
        start = nxt
        i = nxt
    pieces.append(text[start:])
    return [p.strip() for p in pieces if p.strip()]


class Paragraph:
    """A paragraph of prose: the prefix of its first line, the prefix of its other lines, and the text of each line."""

    def __init__(self, first: str, rest: str, text: str, raw: str) -> None:
        self.first = first
        self.rest = rest
        self.texts = [text]
        self.raw = [raw]

    def add(self, text: str, raw: str) -> None:
        self.texts.append(text)
        self.raw.append(raw)

    def lines(self) -> list[str]:
        if any(r.endswith("  ") or r.endswith("\\") for r in self.raw[:-1]):
            return list(self.raw)
        joined = " ".join(t.strip() for t in self.texts if t.strip())
        out = []
        for n, sentence in enumerate(sentences(joined)):
            out.append((self.first if n == 0 else self.rest) + sentence)
        return out


def reformat(text: str) -> str:
    """Returns the text with one sentence per line.

    Keeps everything that is not prose as it is: code, tables, headings, HTML,
    link definitions, and a paragraph that ends a line on purpose, with two
    spaces or a backslash.
    """
    lines = text.split("\n")
    out: list[str] = []
    paragraph: Paragraph | None = None
    # The column where the text of each open list item begins.
    items: list[int] = []
    previous_blank = True

    def flush() -> None:
        nonlocal paragraph
        if paragraph is not None:
            out.extend(paragraph.lines())
            paragraph = None

    i = 0
    while i < len(lines):
        line = lines[i]
        indent = len(line) - len(line.lstrip(" "))
        if line.strip() and not ITEM.match(line) and (previous_blank or paragraph is None):
            # A line that is indented less than an item's text, and does not
            # continue a paragraph, is outside the item.
            while items and indent < items[-1]:
                items.pop()
        container = items[-1] if items else 0

        fence = FENCE.match(line)
        if fence:
            flush()
            marker = fence.group(2)
            out.append(line)
            i += 1
            while i < len(lines):
                out.append(lines[i])
                closing = FENCE.match(lines[i])
                i += 1
                if closing and closing.group(2)[0] == marker[0] and len(closing.group(2)) >= len(marker):
                    break
            previous_blank = False
            continue

        if not line.strip():
            flush()
            out.append(line)
            previous_blank = True
            i += 1
            continue

        if paragraph is None and previous_blank and indent >= container + 4:
            # An indented block of code.
            while i < len(lines) and (not lines[i].strip() or len(lines[i]) - len(lines[i].lstrip(" ")) >= container + 4):
                out.append(lines[i])
                i += 1
            previous_blank = False
            continue

        if paragraph is not None and UNDERLINE.match(line) and not ITEM.match(line):
            # An underline makes the paragraph a heading.
            out.extend(paragraph.raw)
            paragraph = None
            out.append(line)
            previous_blank = False
            i += 1
            continue

        if TABLE.match(line) or HEADING.match(line) or RULE.match(line) or LINK_DEFINITION.match(line):
            flush()
            out.append(line)
            previous_blank = False
            i += 1
            continue

        if HTML.match(line) and paragraph is None:
            while i < len(lines) and lines[i].strip():
                out.append(lines[i])
                i += 1
            previous_blank = False
            continue

        item = ITEM.match(line)
        if item:
            flush()
            column = len(item.group(1)) + len(item.group(2)) + len(item.group(3))
            while items and items[-1] > len(item.group(1)):
                items.pop()
            items.append(column)
            first = line[:column]
            paragraph = Paragraph(first, " " * column, item.group(4), line)
            previous_blank = False
            i += 1
            continue

        quote = QUOTE.match(line)
        if quote and not quote.group(2).strip():
            flush()
            out.append(line)
            previous_blank = True
            i += 1
            continue
        if quote:
            if paragraph is None or not paragraph.first.lstrip().startswith(">"):
                flush()
                prefix = quote.group(1) if quote.group(1).endswith(" ") else quote.group(1) + " "
                paragraph = Paragraph(prefix, prefix, quote.group(2), line)
            else:
                paragraph.add(quote.group(2), line)
            previous_blank = False
            i += 1
            continue

        if paragraph is not None:
            paragraph.add(line, line)
        else:
            if previous_blank:
                while items and indent < items[-1]:
                    items.pop()
            lead = line[:indent]
            paragraph = Paragraph(lead, lead, line[indent:], line)
        previous_blank = False
        i += 1

    flush()
    return "\n".join(out)


def outside_code(text: str) -> Iterator[tuple[int, str]]:
    """Yields the lines that are not in a fenced block of code, each with its number."""
    fence = None
    for number, line in enumerate(text.split("\n"), 1):
        mark = FENCE.match(line)
        if fence is not None:
            if mark and mark.group(2)[0] == fence[0] and len(mark.group(2)) >= len(fence):
                fence = None
        elif mark:
            fence = mark.group(2)
        else:
            yield number, line


def long_rows(text: str) -> list[tuple[int, int]]:
    """Returns the table rows that are longer than MOST_IN_A_ROW, each as its line number and its length."""
    found = []
    for number, line in outside_code(text):
        if TABLE.match(line):
            length = len(LINK_ADDRESS.sub("]", line.rstrip()))
            if length > MOST_IN_A_ROW:
                found.append((number, length))
    return found


def clauses(text: str) -> list[tuple[int, str]]:
    """Returns the headings and the table cells that are clauses, each as its line number and a message."""
    found = []
    for number, line in outside_code(text):
        heading = HEADING_TEXT.match(line)
        if heading:
            labels = [heading.group(1)]
        else:
            labels = CELL_BORDER.split(line) if TABLE.match(line) else []
        for label in map(str.strip, labels):
            clause = CLAUSE.match(label)
            if clause:
                found.append((number, f'{"the heading" if heading else "the table cell"} "{label}" begins with "{clause.group(1)}"'))
    return found


@functools.cache
def sections(document: Path) -> frozenset[str]:
    """Returns the names that links use for a document's sections.

    GitHub makes each name from the section's heading: it changes the heading
    to lower case, removes the punctuation, and replaces each space with a
    hyphen. If a document repeats a name, GitHub adds -1 to the second
    section's name, -2 to the third's, and so on.
    """
    names = set()
    repeats: collections.Counter[str] = collections.Counter()
    for _, line in outside_code(document.read_text(encoding="utf-8")):
        heading = HEADING_TEXT.match(line)
        if heading:
            text = LINK_ADDRESS.sub("]", heading.group(1)).lower()
            name = re.sub(r"[^\w\- ]", "", text).replace(" ", "-")
            names.add(f"{name}-{repeats[name]}" if repeats[name] else name)
            repeats[name] += 1
    return frozenset(names)


def broken_links(document: Path, text: str) -> list[tuple[int, str]]:
    """Returns the links to a file or a section that does not exist, each as its line number and a message."""
    found = []
    for number, line in outside_code(text):
        for start, end in reversed(code_spans(line)):
            line = line[:start] + line[end:]
        for link in LINK.finditer(line):
            address = link.group(1) or link.group(2) or ""
            if OUTSIDE.match(address):
                continue
            name, _, section = address.partition("#")
            target = document.parent / name if name else document
            if not target.exists():
                found.append((number, f"links to {address}, which does not exist"))
            elif section and target.suffix == ".md" and section not in sections(target):
                found.append((number, f"links to {address}, but {target.name} has no such section"))
    return found


def long_comments(text: str) -> list[tuple[int, int]]:
    """Returns the comments in a header that are longer than MOST_COMMENT_LINES, each as its line number and its
    length."""
    found = []
    first = None
    for number, line in enumerate([*text.split("\n"), ""], 1):
        if line.lstrip().startswith("//"):
            first = first or number
        elif first is not None:
            if number - first > MOST_COMMENT_LINES:
                found.append((first, number - first))
            first = None
    return found


def size_exceptions(root: Path) -> dict[str, int]:
    """Reads the files that docs/size-exceptions lists, each with its line number there."""
    path = root / EXCEPTIONS
    lines = path.read_text(encoding="utf-8").split("\n") if path.is_file() else []
    named = ((line.partition("#")[0].strip(), number) for number, line in enumerate(lines, 1))
    return {name: number for name, number in named if name}


def index_list(lines: list[str]) -> tuple[int, int] | None:
    """Returns the range of the index's lines that lists documents, which is all of them, or None if it has none."""
    return (0, len(lines)) if any(line.strip() for line in lines) else None


def claude_table(lines: list[str]) -> tuple[int, int] | None:
    """Returns the range of the rows of the table after "Where to start:" in CLAUDE.md, or None if there is no table."""
    start = next((n for n, line in enumerate(lines) if line.rstrip() == "Where to start:"), None)
    if start is None:
        return None
    first = start + 1
    while first < len(lines) and not lines[first].strip():
        first += 1
    end = first
    while end < len(lines) and TABLE.match(lines[end]):
        end += 1
    return (first, end) if end > first else None


def unlisted_documents(root: Path) -> list[str]:
    """Checks the two lists of the documents in docs/. Returns a message for
    each document that a list leaves out, each name in a list that is not a
    document, and each list that is missing."""
    documents = {path.name for path in (root / "docs").glob("*.md")} - {INDEX}
    problems = []
    for name, find, where, pattern in (
        (f"docs/{INDEX}", index_list, "list of the documents", INDEX_DOCUMENT),
        ("CLAUDE.md", claude_table, 'table after "Where to start:"', CLAUDE_DOCUMENT),
    ):
        path = root / name
        lines = path.read_text(encoding="utf-8").split("\n") if path.is_file() else []
        span = find(lines)
        if span is None:
            problems.append(f"{name}: has no {where}, so its documents were not checked")
            continue
        named: dict[str, int] = {}
        for number in range(*span):
            for match in pattern.finditer(lines[number]):
                if match.group(1) != INDEX:
                    named.setdefault(match.group(1), number + 1)
        for document in sorted(documents - named.keys()):
            problems.append(f"{name}: docs/{document} is not in the {where}")
        for document in sorted(named.keys() - documents):
            problems.append(f"{name}:{named[document]}: the {where} names docs/{document}, which does not exist")
    return problems


def tracked_files(root: Path) -> list[Path]:
    """Returns the Markdown files and the headers that git tracks."""
    listed = subprocess.run(
        ["git", "-C", str(root), "ls-files", "*.md", "*.h"], check=True, capture_output=True, text=True
    ).stdout.split()
    return [root / name for name in listed]


def main(arguments: list[str]) -> int:
    fix = "--fix" in arguments
    names = [a for a in arguments if a != "--fix"]
    root = Path(__file__).resolve().parent.parent
    files = [Path(n) for n in names] if names else tracked_files(root)
    exceptions = size_exceptions(root)

    lines: list[str] = []
    rows: list[str] = []
    labels: list[str] = []
    links: list[str] = []
    sizes: list[str] = []
    over: set[str] = set()
    for path in files:
        full = path.resolve()
        name = (full.relative_to(root) if full.is_relative_to(root) else full).as_posix()
        text = path.read_text(encoding="utf-8")
        if path.suffix == ".h":
            long = [f"{name}:{line}: a comment of {length} lines, over the limit of {MOST_COMMENT_LINES}" for line, length in long_comments(text)]
        else:
            words = len(text.split())
            long = [f"{name}: {words} words, over the limit of {MOST_WORDS}"] if words > MOST_WORDS else []
            rows += [f"{name}:{line}: a table row of {length} characters, over the limit of {MOST_IN_A_ROW}" for line, length in long_rows(text)]
            labels += [f"{name}:{line}: {wrong}" for line, wrong in clauses(text)]
            links += [f"{name}:{line}: {wrong}" for line, wrong in broken_links(path, text)]
            written = reformat(text)
            if written != text:
                lines.append(f"{name}: {'rewritten' if fix else 'does not have one sentence per line'}")
                if fix:
                    path.write_text(written, encoding="utf-8")
        if long:
            over.add(name)
        if name not in exceptions:
            sizes += long

    lists: list[str] = []
    if not names:
        lists = unlisted_documents(root)
        for name, line in exceptions.items():
            if name not in over:
                wrong = "is within its limit" if (root / name).is_file() else "does not exist"
                sizes.append(f"{EXCEPTIONS}:{line}: lists {name}, which {wrong}")

    for problems, advice in (
        (lines, "" if fix else "tools/check-docs.py --fix rewrites them."),
        (rows, "Keep table entries short: put a longer explanation after the table, one sentence per line, or turn the table into a list."),
        (labels, 'Name a thing with a noun in a heading or a table: "Contents", not "What the file holds".'),
        (links, "To link to a section, write its heading in lower case, without punctuation, and with a hyphen for each space."),
        (sizes, f"Shorten a file that is over its limit, or add it to {EXCEPTIONS} if it must be longer. "
                "Remove a file from that list once it is within its limit."),
        (lists, f'Give each document in docs/ a line in docs/{INDEX}, and a place in CLAUDE.md\'s table after "Where to start:".'),
    ):
        for problem in problems:
            print(problem, flush=True)
        if problems and advice:
            print(advice, file=sys.stderr)
    return 1 if rows or labels or links or sizes or lists or (lines and not fix) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
