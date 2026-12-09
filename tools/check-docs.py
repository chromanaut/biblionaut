#!/usr/bin/env python3
"""Fails if a Markdown file does not have one sentence per line.

Git merges a file line by line. A paragraph kept on one line, or wrapped
at a fixed width, puts several sentences on one line, or spreads one change
over the lines after it. Two changes to different sentences of the
paragraph then touch the same line and conflict. With one sentence per
line, they do not. Markdown renders a paragraph the same either way: a
line break inside a paragraph renders as a space.

So every paragraph, and the text of every list item and every quote, must
have one sentence per line: a line ends where a sentence ends, and nowhere
else. The script leaves everything that is not prose as it is: code,
fenced or indented; tables; headings; HTML; link definitions; a paragraph
that ends a line on purpose (with two spaces or a backslash); and an
underlined heading.

A sentence ends at a period, a question mark or an exclamation mark,
together with any closing brackets, quotation marks and emphasis marks
after it, when a space follows and then something that a sentence can
begin with: a capital letter, a digit, a backtick, a bracket, a quotation
mark or an emphasis mark. A sentence does not end inside code
(`find('.')`), after an initial (H. G.), or where the next line would
begin as something else in Markdown (a list, a heading, a quote, a table,
HTML).

A table row is a single line however long it is, so cells that hold
paragraphs have the same problem: two changes to one row touch the same
line. So a row outside code may be at most 300 characters long, where a
link counts as its text and not its address. Anything longer than a short
entry goes after the table, one sentence per line, or the table becomes a
list. --fix does not shorten a row.

Two files list the documents in docs/, for anyone looking for the one
they need: README.md, in its list under the heading Documentation, and
CLAUDE.md, in its table after "Where to start:". Nothing else would show
that a new document is missing from them, so each must name every
document in docs/, and nothing that is not there. A file that has no
such list fails, because then nothing was checked. The script checks the
lists only when it checks the whole repository, and --fix does not
change them.

Usage: tools/check-docs.py [--fix] [FILE ...]
  With no FILE, checks every Markdown file that git tracks, and the two
  lists of the documents. --fix rewrites the files that do not have one
  sentence per line.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

FENCE = re.compile(r"^(\s*)(`{3,}|~{3,})")
TABLE = re.compile(r"^\s*\|")
HEADING = re.compile(r"^\s{0,3}#{1,6}(\s|$)")
RULE = re.compile(r"^\s{0,3}([-*_=])(\s*\1){2,}\s*$")
UNDERLINE = re.compile(r"^\s{0,3}(=+|-+)\s*$")
HTML = re.compile(r"^\s{0,3}<(?![a-zA-Z][a-zA-Z0-9+.-]*:)(?![^>\s]*@)[a-zA-Z/!?]")
LINK_DEFINITION = re.compile(r"^\s{0,3}\[[^\]]+\]:\s")
ITEM = re.compile(r"^(\s*)([-*+]|\d{1,9}[.)])(\s+)(\S.*)$")
QUOTE = re.compile(r"^(\s{0,3}>\s?)(.*)$")

# What a line must not begin with when the script creates it by ending the
# line before at a sentence: Markdown would read such a line as something
# other than more of the paragraph.
NOT_A_START = re.compile(r"^([-*+](\s|$)|\d{1,9}[.)](\s|$)|#{1,6}(\s|$)|>|\||`{3}|~{3}|<|=+\s*$|-+\s*$|\[[^\]]*\]:)")
ENDS = ".?!"
CLOSERS = ")]\"'”’*_"
OPENERS = "`*_([\"'“‘"
MOST_IN_A_ROW = 300
LINK_ADDRESS = re.compile(r"\]\([^)]*\)")

# A document as the README's list links to it, and as CLAUDE.md's table names it.
README_DOCUMENT = re.compile(r"\]\(docs/([^)#\s/]+\.md)(?:#[^)]*)?\)")
CLAUDE_DOCUMENT = re.compile(r"`docs/([^`\s/]+\.md)`")


def code_spans(text: str) -> list[tuple[int, int]]:
    """The positions of the code spans in a line of inline text, as CommonMark defines them."""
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
    """The sentences of a paragraph's text, given on one line."""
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
    """Lines of prose, with the prefix before the text of the first line and the prefix before the others."""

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
    """The text rewritten with one sentence per line."""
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
            # Code, indented.
            while i < len(lines) and (not lines[i].strip() or len(lines[i]) - len(lines[i].lstrip(" ")) >= container + 4):
                out.append(lines[i])
                i += 1
            previous_blank = False
            continue

        if paragraph is not None and UNDERLINE.match(line) and not ITEM.match(line):
            # The paragraph is a heading, underlined.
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


def long_rows(text: str) -> list[tuple[int, int]]:
    """The table rows outside fenced code that are longer than MOST_IN_A_ROW,
    with a link counted as its text, each as its line number and its length."""
    found = []
    fence = None
    for number, line in enumerate(text.split("\n"), 1):
        mark = FENCE.match(line)
        if fence is not None:
            if mark and mark.group(2)[0] == fence[0] and len(mark.group(2)) >= len(fence):
                fence = None
            continue
        if mark:
            fence = mark.group(2)
            continue
        if TABLE.match(line):
            length = len(LINK_ADDRESS.sub("]", line.rstrip()))
            if length > MOST_IN_A_ROW:
                found.append((number, length))
    return found


def readme_list(lines: list[str]) -> tuple[int, int] | None:
    """The lines of the README's section Documentation, up to the next heading of its level."""
    start = next((n for n, line in enumerate(lines) if line.rstrip() == "## Documentation"), None)
    if start is None:
        return None
    end = next((n for n in range(start + 1, len(lines)) if lines[n].startswith("## ")), len(lines))
    return start + 1, end


def claude_table(lines: list[str]) -> tuple[int, int] | None:
    """The rows of the table that follows "Where to start:" in CLAUDE.md."""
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
    """What is wrong with the two lists of the documents in docs/: a document
    that one of them leaves out, a name in one of them that is not a
    document, or a list that is not there."""
    documents = {path.name for path in (root / "docs").glob("*.md")}
    problems = []
    for name, find, where, pattern in (
        ("README.md", readme_list, "list under Documentation", README_DOCUMENT),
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
                named.setdefault(match.group(1), number + 1)
        for document in sorted(documents - named.keys()):
            problems.append(f"{name}: docs/{document} is not in the {where}")
        for document in sorted(named.keys() - documents):
            problems.append(f"{name}:{named[document]}: the {where} names docs/{document}, which does not exist")
    return problems


def markdown_files(root: Path) -> list[Path]:
    listed = subprocess.run(
        ["git", "-C", str(root), "ls-files", "*.md"], check=True, capture_output=True, text=True
    ).stdout.split()
    return [root / name for name in listed]


def main(arguments: list[str]) -> int:
    fix = "--fix" in arguments
    names = [a for a in arguments if a != "--fix"]
    root = Path(__file__).resolve().parent.parent
    files = [Path(n) for n in names] if names else markdown_files(root)

    def shown(path: Path) -> Path:
        return path.relative_to(root) if path.is_absolute() and path.is_relative_to(root) else path

    wrong = []
    long = []
    for path in files:
        text = path.read_text(encoding="utf-8")
        long += [(path, number, length) for number, length in long_rows(text)]
        written = reformat(text)
        if written == text:
            continue
        wrong.append(path)
        if fix:
            path.write_text(written, encoding="utf-8")
    for path in wrong:
        print(f"{shown(path)}: {'rewritten' if fix else 'does not have one sentence per line'}")
    for path, number, length in long:
        print(f"{shown(path)}:{number}: a row of a table of {length} characters, more than {MOST_IN_A_ROW}")
    unlisted = [] if names else unlisted_documents(root)
    for problem in unlisted:
        print(problem)
    if wrong and not fix:
        print("tools/check-docs.py --fix rewrites them.", file=sys.stderr)
    if long:
        print("Keep table entries short: put a longer explanation after the table, one sentence per line, or turn the table into a list.", file=sys.stderr)
    if unlisted:
        print('Give each document in docs/ a line in the README\'s list under Documentation, and a place in CLAUDE.md\'s table after "Where to start:".', file=sys.stderr)
    return 1 if long or unlisted or (wrong and not fix) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
