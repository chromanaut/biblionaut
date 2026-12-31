#!/usr/bin/env python3
"""End-to-end check of tools/check-docs.py, run by CTest.

tools/check-docs.py requires the repository's Markdown to have one
sentence per line, and with --fix rewrites a file that way. This test
passes it files that the test writes, and checks what the tool promises:

  - a paragraph, wrapped at a width or kept on one line, comes out with
    one sentence per line, and so does the text of a list item, under the
    item's marker and at its column, and the text of a quote, each line
    with its mark;
  - a sentence does not end inside code, after an initial, or where the
    line after it would then begin a list;
  - code (fenced and indented), tables, headings, HTML, an underlined
    heading and a paragraph whose lines end on purpose stay unchanged;
  - a file written that way passes, one that is not fails and is named,
    --fix rewrites it that way, and running --fix again changes nothing;
  - a table row of more than 300 characters fails and is named with its
    line, and --fix leaves it as it is and still fails; a row of 300
    passes however long its links' addresses, which are not counted, and
    so does a longer line of code that begins as a row does;
  - checking a whole repository (a copy of the tool in a repository the
    test makes), it passes when docs/README.md, the index of the
    documentation, and CLAUDE.md's table after "Where to start:" each name
    every document in docs/ other than the index, and fails, naming the
    file and the document, when one of them leaves a document out, names
    one that does not exist, or is missing; a document named elsewhere in
    CLAUDE.md does not count, a link to a file outside docs/ does not
    count, and a check of named files does not check the lists.

  check_docs.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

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
    """A table row of `characters` characters, counting a link's text but
    not its long address."""
    return f"| {'x' * (characters - 10)} | [a]({'y' * 200}) |"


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
    """Runs the tool over the whole repository, with these two lists of its
    documents, or with no index if `index` is None."""
    path = repository / "docs" / "README.md"
    if index is None:
        path.unlink(missing_ok=True)
    else:
        path.write_text(index, encoding="utf-8")
    (repository / "CLAUDE.md").write_text(claude, encoding="utf-8")
    return run(tool)


def check_documents_listed(tools: Path, work: Path, failures: list[str]) -> None:
    repository = work / "repository"
    (repository / "tools").mkdir(parents=True)
    (repository / "docs").mkdir()
    shutil.copy(tools / "check-docs.py", repository / "tools")
    tool = repository / "tools" / "check-docs.py"
    for name in ("alpha", "beta"):
        (repository / "docs" / f"{name}.md").write_text(f"# {name}\n", encoding="utf-8")
    subprocess.run(["git", "init", "-q", str(repository)], capture_output=True, check=True)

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
    if checked.returncode != 1 or "long.md:3: a row of a table of 301 characters" not in checked.stdout:
        failures.append(f"a row of 301 characters was not refused and named with its line: {checked.returncode} {checked.stdout}")
    fixed = run(tool, "--fix", str(long))
    if fixed.returncode != 1 or long.read_text(encoding="utf-8") != LONG_ROW:
        failures.append(f"--fix changed a long row, or passed it: {fixed.returncode} {fixed.stdout}")

    check_documents_listed(tools, work, failures)

    for failure in failures:
        print(f"FAIL: {failure}")
    if failures:
        return 1
    print("check-docs: every case passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
