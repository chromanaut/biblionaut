#!/usr/bin/env python3
"""Fails if a Markdown file is not written a sentence to a line.

Git merges a file line by line. A paragraph kept on one line, or wrapped
at a width, puts several sentences on a line, or spreads one change over
the lines after it; so two changes to different sentences of a paragraph
meet on the same line and conflict. Written a sentence to a line, they do
not. Markdown shows a paragraph the same either way: a line ending inside
a paragraph is a space.

So every paragraph, and the text of every item of a list and of a quote,
is a sentence to a line: a line ends where a sentence does, and nowhere
else. What is not prose is left as it is: code, between fences or
indented; tables; headings; HTML; definitions of links; and a paragraph
that ends a line on purpose (two spaces or a backslash) or is a heading
underlined.

A sentence ends at a full stop, a question mark or an exclamation mark,
with any closing brackets, quotation marks and marks of emphasis after it,
where a space follows and then something a sentence can begin with: a
capital, a figure, a backtick, a bracket, a quotation mark or a mark of
emphasis. Not inside code (`find('.')`), not after an initial (H. G.), and
not where the line after would begin as something else in Markdown (a
list, a heading, a quote, a table, HTML).

A row of a table is one line however long it is, so cells that hold
paragraphs have the same fault: two changes to one row meet on its line.
So a row, outside code, may be 300 characters at the most, a link counted
by its text and not by where it leads. What is more than a short entry
goes after the table, a sentence to a line, or the table becomes a list.
--fix does not shorten a row.

Usage: tools/check-docs.py [--fix] [FILE ...]
  With no FILE, every Markdown file git has. --fix rewrites the files that
  are not written a sentence to a line.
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

# What a line may not begin with when it is made by ending the line before
# at a sentence: it would be read as something other than more of the
# paragraph.
NOT_A_START = re.compile(r"^([-*+](\s|$)|\d{1,9}[.)](\s|$)|#{1,6}(\s|$)|>|\||`{3}|~{3}|<|=+\s*$|-+\s*$|\[[^\]]*\]:)")
ENDS = ".?!"
CLOSERS = ")]\"'”’*_"
OPENERS = "`*_([\"'“‘"
MOST_IN_A_ROW = 300
LINK_ADDRESS = re.compile(r"\]\([^)]*\)")


def code_spans(text: str) -> list[tuple[int, int]]:
    """Where the code spans of a line of inline text are, as CommonMark has them."""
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
    """Lines of prose, with what goes before the text of its first line and of the rest."""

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
    """The text written a sentence to a line."""
    lines = text.split("\n")
    out: list[str] = []
    paragraph: Paragraph | None = None
    # The column the text of each open item of a list begins at.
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
            # A line less indented than an item's text, and not more of a
            # paragraph, is past the item.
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
    """The rows of tables, outside fenced code, longer than MOST_IN_A_ROW,
    a link counted by its text: each as its line's number and its length."""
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
        print(f"{shown(path)}: {'rewritten' if fix else 'not written a sentence to a line'}")
    for path, number, length in long:
        print(f"{shown(path)}:{number}: a row of a table of {length} characters, more than {MOST_IN_A_ROW}")
    if wrong and not fix:
        print("tools/check-docs.py --fix rewrites them.", file=sys.stderr)
    if long:
        print("A table holds short entries: what is more goes after it, a sentence to a line, or the table becomes a list.", file=sys.stderr)
    return 1 if long or (wrong and not fix) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
