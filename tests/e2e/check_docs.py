#!/usr/bin/env python3
"""End-to-end check of tools/check-docs.py, run by CTest.

tools/check-docs.py holds the repository's Markdown to a sentence to a
line, and with --fix writes a file so. Here it is given files the test
writes, and what is checked is what it promises:

  - a paragraph, wrapped at a width or kept on one line, comes out a
    sentence to a line, and so does the text of an item of a list, under
    the item's marker and at its column, and of a quote, each line with
    its mark;
  - a sentence is not ended inside code, after an initial, or where the
    line after would begin a list;
  - code (fenced and indented), tables, headings, HTML, a heading
    underlined and a paragraph whose lines end on purpose are left as
    they are;
  - a file written so passes, one that is not fails and is named, --fix
    writes it so, and writing it again changes nothing;
  - a row of a table of more than 300 characters fails, named with its
    line, and --fix leaves it and still fails; one of 300 passes however
    long the addresses of its links, which are not counted, and so does a
    longer line of code that begins as a row does.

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
    """A row of a table of that many characters, a link's text among them
    and its long address not."""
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

    for failure in failures:
        print(f"FAIL: {failure}")
    if failures:
        return 1
    print("check-docs: every case as promised")
    return 0


if __name__ == "__main__":
    sys.exit(main())
