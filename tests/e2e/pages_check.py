#!/usr/bin/env python3
"""End-to-end check of the pages check, run by CTest.

A device runs the pages check (reader/pages_check.h) to measure how long
it takes to lay out the pages of a book: the check lays out every
chapter of the bundles in the book viewer's folder of bundles on the
card in pages, in each of the ways that someone reading can reach a page. This test runs it in the
desktop application, over a folder that stands in for the card, on
bundles that the test makes: one whose chapters `bn-bundle
write-chapter` writes from chapters generated here, and one that
`bn-bundle import` makes of a book. The test compares what the check
reports for each way (pages, lines and the checksum of the pages) with
what `bn-pages figures` prints for the same bundle and the same
hyphenation table, which is how a device's pages are shown to match the
desktop's; and pages_tool.py checks `bn-pages` itself against a second
implementation of pagination.

Then what is not a bundle: a file in the folder that is not a bundle
fails the run while the check still goes through the others, the check
skips the files and folders that a computer leaves beside the real ones,
and a card with no such folder fails the run.

usage: pages_check.py APP BN_TRACE BN_PAGES BN_BUNDLE BUILT_IN_TABLE WORK_DIR
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
import segment_tool  # noqa: E402
from epub_tool import Failure, expect  # noqa: E402

WAYS = ("down", "up", "entered")


def run(command: list, **more) -> subprocess.CompletedProcess:
    return subprocess.run([str(part) for part in command], capture_output=True, check=False, **more)


def log_lines(trace_tool: Path, capture: Path) -> list[str]:
    result = run([trace_tool, capture])
    expect(result.returncode == 0, f"bn-trace exited with {result.returncode} and printed {result.stderr!r}")
    lines = []
    for line in result.stdout.decode("utf-8", "replace").splitlines():
        match = re.match(r"\[\s*[\d.]+\] log  (.*)$", line)
        if match:
            lines.append(match.group(1))
    return lines


def run_check(app: Path, trace_tool: Path, card: Path, capture: Path) -> list[str]:
    """Runs the check until it has logged its last line, which this function looks for in what the application has
    sent so far, and for no longer than ten minutes."""
    capture.unlink(missing_ok=True)
    environment = dict(os.environ, BN_SERIAL_OUT=str(capture), BN_STORAGE=str(card), BN_PAGES_CHECK="1",
                       BN_DISPLAY_SPEED="20")
    for other in ("BN_STORAGE_CHECK", "BN_BOOK_CHECK", "BN_BOOK_CHECK_BRIEF", "BN_LAYOUT_CHECK"):
        environment.pop(other, None)
    limit = 600
    application = subprocess.Popen([str(app), "--run-ms", str(limit * 1000)], env=environment,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    began = time.monotonic()
    said_its_last = False
    try:
        while application.poll() is None and time.monotonic() - began < limit + 30:
            if capture.exists() and b"pages check: the longest step: " in capture.read_bytes():
                said_its_last = True
                break
            time.sleep(0.1)
    finally:
        if application.poll() is None:
            application.terminate()
        errors = application.communicate()[1]
    expect(said_its_last, f"the pages check had not logged its last line after {time.monotonic() - began:.0f} s; the "
           f"application exited with {application.returncode} and printed {errors!r}")
    return log_lines(trace_tool, capture)


def said_of_bundles(lines: list[str]) -> dict[str, dict]:
    """What the check reported for each bundle that it went through, by the bundle's name."""
    numbers: dict[str, str] = {}
    found: dict[str, dict] = {}
    for line in lines:
        match = re.fullmatch(r"pages check: bundle (\d+) is /\.biblionaut/bundles/(.+)\.", line)
        if match:
            numbers[match.group(1)] = match.group(2)
            found[match.group(2)] = {}
            continue
        match = re.fullmatch(r"pages check: bundle (\d+): (.*)", line)
        if not match or match.group(1) not in numbers:
            continue
        bundle, rest = found[numbers[match.group(1)]], match.group(2)
        match = re.fullmatch(r"(\d+) chapters? of (\d+) documents?, (\d+) blocks?, (\d+) characters?\.", rest)
        if match:
            bundle["book"] = tuple(int(word) for word in match.groups())
        match = re.fullmatch(r"(down|up|entered): (\d+) pages?, (\d+) lines?, (\d+) cut short, (\d+) lines? at the "
                             r"most; checksum ([0-9a-f]{8})\.", rest)
        if match:
            expect(match.group(4) == "0", f"the pages check logs a page that was cut short: {line}")
            bundle[match.group(1)] = (int(match.group(2)), int(match.group(3)), match.group(6))
        match = re.fullmatch(r"down again, every step timed: (\d+) pages?, (\d+) lines?; checksum ([0-9a-f]{8}); "
                             r"\d+ ms\.", rest)
        if match:
            bundle["again"] = (int(match.group(1)), int(match.group(2)), match.group(3))
    return found


def figures_of(pages_tool: Path, bundle: Path, table: Path) -> dict:
    """What bn-pages figures prints for the bundle, in the check's terms."""
    result = run([pages_tool, "figures", bundle, "--table", table])
    expect(result.returncode == 0, f"bn-pages figures exited with {result.returncode} and printed {result.stderr!r}")
    printed = result.stdout.decode()
    match = re.fullmatch(r"chapters (\d+) of (\d+), blocks (\d+), characters (\d+)\n"
                         r"down: pages (\d+), lines (\d+), checksum ([0-9a-f]{8})\n"
                         r"up: pages (\d+), lines (\d+), checksum ([0-9a-f]{8})\n"
                         r"entered: pages (\d+), lines (\d+), checksum ([0-9a-f]{8})\n", printed)
    expect(match is not None, f"bn-pages figures printed unexpected output:\n{printed}")
    words = match.groups()
    figures: dict = {"book": tuple(int(word) for word in words[:4])}
    for number, way in enumerate(WAYS):
        figures[way] = (int(words[4 + 3 * number]), int(words[5 + 3 * number]), words[6 + 3 * number])
    return figures


def compare(said: dict[str, dict], name: str, expected: dict, everything: str) -> None:
    expect(name in said, f"the pages check logged nothing about {name}:\n{everything}")
    got = said[name]
    for what in ("book",) + WAYS:
        expect(got.get(what) == expected[what], f"{name}, {what}: the pages check reports {got.get(what)} and bn-pages "
               f"{expected[what]}:\n{everything}")
    expect(got.get("again") == expected["down"],
           f"{name}: on the second pass down, the pages check reports {got.get('again')}")


def main() -> int:
    if len(sys.argv) != 7:
        print(__doc__, file=sys.stderr)
        return 2
    app, trace_tool, pages_tool, bundle_tool, table = (Path(argument) for argument in sys.argv[1:6])
    work = Path(sys.argv[6])
    shutil.rmtree(work, ignore_errors=True)
    card = work / "card"
    pages = card / ".biblionaut" / "bundles"
    pages.mkdir(parents=True)
    capture = work / "capture.bin"
    try:
        books = epub_tool.books(work)

        # A bundle with chapters written from chapters generated here: one
        # with long text and runs in another language, and one with more
        # blocks than an index page holds; the bundle's other documents
        # are not imported.
        written = pages / "written.bundle"
        made = run([bundle_tool, "make", books[0], written, "--written", 1_795_000_000])
        expect(made.returncode == 0, f"bn-bundle make exited with {made.returncode} and printed {made.stderr!r}")
        for number, chapter in ((0, segment_tool.make_chapter(21, 20, [b"fr"], True)),
                                (2, segment_tool.make_chapter(22, 260, [], False))):
            described = work / f"chapter-{number}.txt"
            described.write_bytes(segment_tool.to_text(chapter))
            wrote = run([bundle_tool, "write-chapter", written, number, described])
            expect(wrote.returncode == 0,
                   f"write-chapter {number} exited with {wrote.returncode} and printed {wrote.stderr!r}")

        # A bundle of a book, as importing makes one.
        imported = pages / "imported.bundle"
        for command in (["make", books[1], imported, "--written", 1_795_000_000], ["import", books[1], imported, "all"]):
            made = run([bundle_tool] + command)
            expect(made.returncode == 0,
                   f"bn-bundle {command[0]} exited with {made.returncode} and printed {made.stderr!r}")

        # What a computer leaves beside the files it copies, and a folder:
        # none of them is a bundle that the check should open.
        (pages / "._written.bundle").write_bytes(b"\x00\x05\x16\x07")
        (pages / ".hidden").write_bytes(b"nothing")
        (pages / "a-folder").mkdir()
        shutil.copy(written, pages / "a-folder" / "inside.bundle")

        lines = run_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("pages check: passed." in lines, f"the pages check should pass:\n{everything}")
        expect(any(re.fullmatch(r"pages check: pages 1760 quarter pixels wide and 760 pixels high, in the made-up "
                                r"face; words broken by the built-in table, \d+ bytes\.", line) for line in lines),
               f"the pages check did not log its page size, face and hyphenation table:\n{everything}")
        said = said_of_bundles(lines)
        expect(sorted(said) == ["imported.bundle", "written.bundle"],
               f"the pages check opened the bundles {sorted(said)}\n"
               f"{everything}")
        pages_set = 0
        documents = {}
        for name in said:
            expected = figures_of(pages_tool, pages / name, table)
            documents[name] = expected["book"][1]
            compare(said, name, expected, everything)
            expect(expected["down"][0] > 10, f"{name}: the bundle should have more than a few pages: {expected}")
            pages_set += sum(expected[way][0] for way in WAYS)
        expect(said["written.bundle"]["book"][:3] == (2, documents["written.bundle"], 280),
               f"the pages check reports the wrong chapters or blocks for the bundle written here: "
               f"{said['written.bundle']['book']}")
        expect(any(re.fullmatch(r"pages check: 2 bundles, \d+ chapters, \d+ blocks, \d+ characters\.", line)
                   for line in lines), f"the pages check did not log its totals:\n{everything}")
        expect(not any("FAILED" in line for line in lines), f"the pages check logged a failure:\n{everything}")
        for line in lines:
            expect(len(line) < 192 and line.endswith("."),
                   f"the pages check logged a line that is too long or does not end with a period: {line!r}")

        # A file that is not a bundle fails the run; the check still goes
        # through a bundle beside it, with the same result as before.
        (pages / "not-one.bundle").write_bytes(bytes(range(256)) * 40)
        written.unlink()
        lines = run_check(app, trace_tool, card, capture)
        everything = "\n".join(lines)
        expect("pages check: passed." not in lines, f"the pages check should fail:\n{everything}")
        expect(any(re.fullmatch(r"pages check: bundle \d+: FAILED\. /\.biblionaut/bundles/not-one\.bundle: the check cannot read it "
                                r"as a bundle: .+\.", line) for line in lines),
               f"the pages check did not log that it cannot read not-one.bundle:\n{everything}")
        expect(any(line.startswith("pages check: FAILED: the check could not lay out 1 of 2 bundles,")
                   for line in lines),
               f"the pages check did not log that it failed 1 of 2 bundles:\n{everything}")
        again = said_of_bundles(lines)
        expect(again == {"imported.bundle": said["imported.bundle"]},
               f"the pages check reports imported.bundle differently from before:\n"
               f"{everything}")

        # No folder of bundles at all.
        shutil.rmtree(pages)
        lines = run_check(app, trace_tool, card, capture)
        expect(any(line.startswith("pages check: FAILED. The check cannot list /.biblionaut/bundles: ") for line in lines)
               and "pages check: passed." not in lines,
               "with no folder, the pages check did not report that it cannot list /.biblionaut/bundles:\n" + "\n".join(lines))
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"The pages check and bn-pages agree about {pages_set} pages of 2 bundles, each reached three ways.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
