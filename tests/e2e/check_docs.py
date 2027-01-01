#!/usr/bin/env python3
"""Tests tools/check-docs.py on files that this script writes. CTest runs it.

Without file names, check-docs.py checks a whole repository. It then also checks
that docs/README.md and CLAUDE.md list every document, and that
docs/size-exceptions lists only files that need it. This script tests those
checks in a small repository that it creates.

  check_docs.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import runpy
import shutil
import subprocess
import sys
from pathlib import Path

GIVEN = """\
# A heading. It stays as it is.

The first sentence is wrapped
at a width. The second is short. And the
third ends here.

One line with `find('.')`. Then code, and H. G. Wells. Then a figure: 1. 2) stays.

- An item that is wrapped. Its second
  sentence goes on. Its third.
  - A nested item. Its second.
1. An ordered one. Its second.

> A quote of two sentences. Its second.
>
> Another paragraph of it. And more.

```
Code. Is left. As it is.
```

    Indented code. Is left too.

| A table. | Of cells. |
|---|---|
| One. Two. | Three. |

<div>HTML. Is left.</div>

A heading underlined. With two sentences.
---

Lines that end on purpose.\\
Are left. As they are.
"""

WRITTEN = """\
# A heading. It stays as it is.

The first sentence is wrapped at a width.
The second is short.
And the third ends here.

One line with `find('.')`.
Then code, and H. G. Wells.
Then a figure: 1. 2) stays.

- An item that is wrapped.
  Its second sentence goes on.
  Its third.
  - A nested item.
    Its second.
1. An ordered one.
   Its second.

> A quote of two sentences.
> Its second.
>
> Another paragraph of it.
> And more.

```
Code. Is left. As it is.
```

    Indented code. Is left too.

| A table. | Of cells. |
|---|---|
| One. Two. | Three. |

<div>HTML. Is left.</div>

A heading underlined. With two sentences.
---

Lines that end on purpose.\\
Are left. As they are.
"""


def row(characters: int) -> str:
    """Returns a table row of `characters` characters. The count includes a
    link's text, but not its address, which is long.
    """
    return f"| {'x' * (characters - 10)} | [a](https://{'y' * 200}) |"


SHORT_ROWS = f"""\
| A | B |
|---|---|
{row(300)}

```
| {'z' * 400} |
```
"""

LONG_ROW = f"""\
| A | B |
|---|---|
{row(301)}
"""


# Every link in this document works. The links lead to TARGET.
WORKING_LINKS = """\
# Working links

- [A file](target.md) and [a picture](picture.png).
- [A section](target.md#whats-new-in-v2-and-c) and [one of this document](#working-links).
- [The first of two sections with one name](target.md#again), and [the second](target.md#again-1).
- <a href="target.md#again">An HTML link</a> and <img src="picture.png">.
- [A page on the web](https://example.com/missing.md#missing).
- `[Code](missing.md)`, and [`code` in a link](target.md).

```
[Code](missing.md)
```
"""

TARGET = """\
# Target

## What's new in `v2`, and C++?

## Again

## Again

```
# Not a heading
```
"""

# Links that do not work, and the message that check-docs.py prints for each.
BROKEN_LINKS = {
    "[a file](missing.md)": "links to missing.md, which does not exist",
    "![a picture](missing.png)": "links to missing.png, which does not exist",
    "[a section](target.md#missing)": "links to target.md#missing, but target.md has no such section",
    "[a section of this document](#missing)": "links to #missing, but broken.md has no such section",
    "[a third section with one name](target.md#again-2)": "links to target.md#again-2, but target.md has no such section",
    "[a heading in code](target.md#not-a-heading)": "links to target.md#not-a-heading, but target.md has no such section",
    "`code`, then [a file](missing.md)": "links to missing.md, which does not exist",
    '<a href="missing.md">a file</a>': "links to missing.md, which does not exist",
    '<img src="missing.png">': "links to missing.png, which does not exist",
}

# Headings and table cells that check-docs.py accepts. It does not check prose or code.
NOUNS = """\
# Contents

## How it works

## `where`, a command

Where a file is missing, the check fails.

| Item | Whereabouts |
|---|---|
| The whole file | It is where the index begins |
| `which` | \\| What follows an escaped border |

```
# What is code
| What | Where |
```
"""

# Headings and table cells that are clauses, and the message that check-docs.py prints for each.
CLAUSES = {
    "## What it does": 'the heading "What it does" begins with "What"',
    "#### Which file is the cover ####": 'the heading "Which file is the cover" begins with "Which"',
    "# *Where* a note ends": 'the heading "*Where* a note ends" begins with "Where"',
    "| What it holds | Bytes |": 'the table cell "What it holds" begins with "What"',
    "| Bytes | Which file |": 'the table cell "Which file" begins with "Which"',
    "  | 4 | where the text begins | Yes |": 'the table cell "where the text begins" begins with "where"',
    "| 4 | **Where** the text begins |": 'the table cell "**Where** the text begins" begins with "Where"',
    "| _What_ it holds | 4 |": 'the table cell "_What_ it holds" begins with "What"',
    '| "What it holds" | 4 |': 'the table cell ""What it holds"" begins with "What"',
    "| [Where it begins](#clauses) | 4 |": 'the table cell "[Where it begins](#clauses)" begins with "Where"',
    "| What's new | 4 |": 'the table cell "What\'s new" begins with "What"',
}


def run(tool: Path, *arguments: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, str(tool), *arguments], capture_output=True, text=True, check=False)


INDEX = """\
# The documentation

Start with [the project](../README.md#a-section) or [this index](README.md).

## The first part

- [Alpha](alpha.md): the first.
- [Beta](beta.md#a-section): the second.
"""

CLAUDE = """\
# CLAUDE.md

Where to start:

| To work on | Read |
|---|---|
| The first | `docs/alpha.md` |
| The second | `docs/beta.md` (A section) |

More about `docs/beta.md`.
"""


def check_lists(tool: Path, repository: Path, index: str | None, claude: str) -> subprocess.CompletedProcess[str]:
    """Writes `index` to docs/README.md and `claude` to CLAUDE.md, and runs
    check-docs.py. If `index` is None, removes docs/README.md.
    """
    path = repository / "docs" / "README.md"
    if index is None:
        path.unlink(missing_ok=True)
    else:
        path.write_text(index, encoding="utf-8")
    (repository / "CLAUDE.md").write_text(claude, encoding="utf-8")
    return run(tool)


def make_repository(tools: Path, repository: Path) -> Path:
    """Makes a repository with two documents and a copy of check-docs.py, and returns the path of the copy."""
    (repository / "tools").mkdir(parents=True)
    (repository / "docs").mkdir()
    shutil.copy(tools / "check-docs.py", repository / "tools")
    for name in ("alpha", "beta"):
        (repository / "docs" / f"{name}.md").write_text(f"# {name}\n", encoding="utf-8")
    subprocess.run(["git", "init", "-q", str(repository)], capture_output=True, check=True)
    return repository / "tools" / "check-docs.py"


def check_links(tool: Path, work: Path, failures: list[str]) -> None:
    (work / "target.md").write_text(TARGET, encoding="utf-8")
    (work / "picture.png").touch()
    working = work / "working.md"
    working.write_text(WORKING_LINKS, encoding="utf-8")
    checked = run(tool, str(working))
    if checked.returncode != 0:
        failures.append(f"working links failed: {checked.stdout}{checked.stderr}")

    broken = work / "broken.md"
    for link, expected in BROKEN_LINKS.items():
        broken.write_text(f"# Broken\n\nThis is {link}.\n", encoding="utf-8")
        checked = run(tool, str(broken))
        if checked.returncode != 1 or f"broken.md:3: {expected}\n" not in checked.stdout:
            failures.append(f"{link} did not fail with {expected!r}: {checked.returncode} {checked.stdout}")


def check_clauses(tool: Path, work: Path, failures: list[str]) -> None:
    nouns = work / "nouns.md"
    nouns.write_text(NOUNS, encoding="utf-8")
    checked = run(tool, str(nouns))
    if checked.returncode != 0:
        failures.append(f"headings and table cells without a clause failed: {checked.stdout}{checked.stderr}")

    clauses = work / "clauses.md"
    for line, expected in CLAUSES.items():
        clauses.write_text(f"# Clauses\n\n{line}\n", encoding="utf-8")
        for arguments in ([str(clauses)], ["--fix", str(clauses)]):
            checked = run(tool, *arguments)
            if checked.returncode != 1 or not checked.stdout.endswith(f"clauses.md:3: {expected}\n"):
                failures.append(f"{line} did not fail with {expected!r}: {checked.returncode} {checked.stdout}")


def check_sizes(tools: Path, work: Path, failures: list[str]) -> None:
    repository = work / "sizes"
    tool = make_repository(tools, repository)
    limits = runpy.run_path(str(tool))
    words, lines = limits["MOST_WORDS"], limits["MOST_COMMENT_LINES"]
    (repository / "docs" / "README.md").write_text(INDEX, encoding="utf-8")
    (repository / "CLAUDE.md").write_text(CLAUDE, encoding="utf-8")
    (repository / "README.md").write_text("# A section\n", encoding="utf-8")
    (repository / "docs" / "beta.md").write_text("# beta\n\n## A section\n", encoding="utf-8")
    document = repository / "docs" / "alpha.md"
    header = repository / "long.h"
    exceptions = repository / "docs" / "size-exceptions"

    def check(case: str, document_words: int, comment_lines: int, listed: str, expected: list[str]) -> None:
        """Runs check-docs.py, and expects it to print exactly these lines, or to pass if there are none."""
        document.write_text(" ".join(["word"] * document_words) + "\n", encoding="utf-8")
        # This header has two comments with code between them, which must not count as one.
        header.write_text("#pragma once\n\n" + "  // Text.\n" * comment_lines + "int a;\n// Text.\n", encoding="utf-8")
        exceptions.write_text(listed, encoding="utf-8")
        subprocess.run(["git", "-C", str(repository), "add", "--all"], capture_output=True, check=True)
        checked = run(tool)
        if checked.returncode != (1 if expected else 0) or checked.stdout.splitlines() != expected:
            failures.append(f"{case}: expected {expected}, and got {checked.returncode} {checked.stdout}{checked.stderr}")

    long_document = f"docs/alpha.md: {words + 1} words, over the limit of {words}"
    long_comment = f"long.h:3: a comment of {lines + 1} lines, over the limit of {lines}"
    both = "# The long files.\ndocs/alpha.md\nlong.h  # Why.\n"
    check("files at their limits", words, lines, "", [])
    check("files over their limits", words + 1, lines + 1, "", [long_document, long_comment])
    check("files over their limits that are listed", words + 1, lines + 1, both, [])
    check("a listed file within its limit", words, lines + 1, both,
          ["docs/size-exceptions:2: lists docs/alpha.md, which is within its limit"])
    check("a listed file that does not exist", words, lines, "gone.md\n",
          ["docs/size-exceptions:1: lists gone.md, which does not exist"])

    check("files over their limits, one of them listed", words + 1, lines + 1, "docs/alpha.md\n", [long_comment])
    named = run(tool, str(document))
    if named.returncode != 0:
        failures.append(f"a listed file failed when the command named it: {named.stdout}{named.stderr}")
    named = run(tool, str(header))
    if named.returncode != 1 or named.stdout.splitlines() != [long_comment]:
        failures.append(f"an unlisted header passed when the command named it: {named.returncode} {named.stdout}{named.stderr}")


def check_documents_listed(tools: Path, work: Path, failures: list[str]) -> None:
    repository = work / "repository"
    tool = make_repository(tools, repository)

    checked = check_lists(tool, repository, INDEX, CLAUDE)
    if checked.returncode != 0:
        failures.append(f"lists that name every document failed: {checked.stdout}{checked.stderr}")

    cases = [
        (
            "an index that leaves a document out",
            INDEX.replace("- [Beta](beta.md#a-section): the second.\n", ""),
            CLAUDE,
            "docs/README.md: docs/beta.md is not in the list of the documents",
        ),
        (
            "a CLAUDE.md that names a document only after its table",
            INDEX,
            CLAUDE.replace("| The second | `docs/beta.md` (A section) |\n", ""),
            'CLAUDE.md: docs/beta.md is not in the table after "Where to start:"',
        ),
        (
            "an index that names a document that does not exist",
            INDEX.replace("the second.\n", "the second.\n- [Gamma](gamma.md): the third.\n"),
            CLAUDE,
            "docs/README.md:9: the list of the documents names docs/gamma.md, which does not exist",
        ),
        (
            "a repository with no index",
            None,
            CLAUDE,
            "docs/README.md: has no list of the documents, so its documents were not checked",
        ),
        (
            'a CLAUDE.md with no "Where to start:"',
            INDEX,
            CLAUDE.replace("Where to start:", "Where to begin:"),
            'CLAUDE.md: has no table after "Where to start:", so its documents were not checked',
        ),
        (
            'a CLAUDE.md with no table after "Where to start:"',
            INDEX,
            CLAUDE.replace("Where to start:\n\n", "Where to start:\n\nSee below.\n\n"),
            'CLAUDE.md: has no table after "Where to start:", so its documents were not checked',
        ),
    ]
    for case, index, claude, expected in cases:
        checked = check_lists(tool, repository, index, claude)
        if checked.returncode != 1 or expected not in checked.stdout:
            failures.append(f"{case} was not refused with {expected!r}: {checked.returncode} {checked.stdout}")

    named = run(tool, str(repository / "docs" / "alpha.md"))
    if named.returncode != 0:
        failures.append(f"a check of named files checked the lists: {named.stdout}{named.stderr}")


def main() -> int:
    tools = Path(sys.argv[1])
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    tool = tools / "check-docs.py"
    failures = []

    given = work / "given.md"
    given.write_text(GIVEN, encoding="utf-8")
    written = work / "written.md"
    written.write_text(WRITTEN, encoding="utf-8")

    checked = run(tool, str(written))
    if checked.returncode != 0:
        failures.append(f"a file written so failed: {checked.stdout}{checked.stderr}")

    checked = run(tool, str(given))
    if checked.returncode != 1 or "given.md" not in checked.stdout:
        failures.append(f"a file not written so was not refused and named: {checked.returncode} {checked.stdout}")

    fixed = run(tool, "--fix", str(given))
    if fixed.returncode != 0:
        failures.append(f"--fix failed: {fixed.stdout}{fixed.stderr}")
    if given.read_text(encoding="utf-8") != WRITTEN:
        got = given.read_text(encoding="utf-8")
        failures.append("--fix wrote:\n" + got)

    again = run(tool, "--fix", str(given))
    if again.returncode != 0 or again.stdout or given.read_text(encoding="utf-8") != WRITTEN:
        failures.append(f"--fix a second time changed something: {again.stdout}")

    short = work / "short.md"
    short.write_text(SHORT_ROWS, encoding="utf-8")
    checked = run(tool, str(short))
    if checked.returncode != 0:
        failures.append(f"rows of 300 characters, and code, failed: {checked.stdout}{checked.stderr}")

    long = work / "long.md"
    long.write_text(LONG_ROW, encoding="utf-8")
    checked = run(tool, str(long))
    if checked.returncode != 1 or "long.md:3: a table row of 301 characters" not in checked.stdout:
        failures.append(f"a row of 301 characters was not refused and named with its line: {checked.returncode} {checked.stdout}")
    fixed = run(tool, "--fix", str(long))
    if fixed.returncode != 1 or long.read_text(encoding="utf-8") != LONG_ROW:
        failures.append(f"--fix changed a long row, or passed it: {fixed.returncode} {fixed.stdout}")

    check_clauses(tool, work, failures)
    check_links(tool, work, failures)
    check_sizes(tools, work, failures)
    check_documents_listed(tools, work, failures)

    for failure in failures:
        print(f"FAIL: {failure}")
    if failures:
        return 1
    print("check-docs: every case passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
