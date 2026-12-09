#!/usr/bin/env python3
"""End-to-end check of the characters that `bn-bundle` reports a book's chapters use, run by CTest.

Each chapter's segment has a page of characters, which records the
characters that its text uses. `bn-bundle figures` and `bn-bundle
characters` collect them for a book and compare them with a fonts image:
how many of them a page draws, and how many of those no face of the
image has. This test writes chapters of text that it chooses into two
bundles with `bn-bundle write-chapter`. It computes the characters a
second way, from that text, and computes what an image lacks from the
font files' own tables of characters, which a plain parser
(font_tool.FontFile) reads without the image or the code that reads it:

  - `bn-bundle figures --fonts` reports for each bundle how many
    characters its chapters use, in how many rows of 256, how many of
    them a page draws (not a control character, a soft hyphen or a zero
    width space, which are never drawn), and how many of those are in no
    face: those of the text that no font file of the image has, or that
    the preset did not ask to draw;
  - `bn-bundle characters` reports the same for both bundles together,
    names the missing characters, and writes a preset of the characters
    drawn and the characters that the firmware draws itself; an image
    built from that preset with the same fonts lacks only what no font
    file has.

usage: book_characters.py BN_BUNDLE BN_FONT NOTO_DIR COURIER_DIR WORK_DIR
"""

from __future__ import annotations

import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402
import segment_tool  # noqa: E402
from epub_tool import Failure, expect  # noqa: E402
from font_tool import FontFile  # noqa: E402
from pages_tool import run  # noqa: E402

# The text of each chapter of each bundle. Latin with punctuation; Greek
# with polytonic accents; Cyrillic; Chinese, and a mathematical letter
# past the first 65,536 characters, which none of the fonts has; a soft
# hyphen and a zero width space, which are never drawn; and a line end
# and a tab, which are not characters that a page draws.
FIRST = ["Plain words, with “quotes” — and a dash.", "Ελληνικἀ "
         "ἄρχή", "soft­hyphen and zero​width"]
SECOND = ["Кириллица", "中文 \U0001d400 bold",
          "a line\nended\tand tabbed"]
NEVER_DRAWN = {0x00AD, 0x200B}
# The characters that the firmware draws itself (layout/font_coverage.h).
READERS_OWN = set(range(0x20, 0x7F)) | {0x2010, 0x2022, 0x25AA, 0x25E6, 0xFFFD}
# The characters that the first image's preset requests.
ASKED = "U+0020-U+007E U+0370-U+03FF U+0400-U+04FF U+1F00-U+1FFF U+2010-U+2027"


def asked_set(runs: str) -> set[int]:
    characters: set[int] = set()
    for run_text in runs.split():
        first, _, last = run_text.partition("-")
        characters |= set(range(int(first[2:], 16), int((last or first)[2:], 16) + 1))
    return characters


def drawn(characters: set[int]) -> set[int]:
    return {c for c in characters if c >= 0x20 and not 0x7F <= c <= 0x9F and c not in NEVER_DRAWN}


def rows_said(characters: set[int]) -> str:
    rows = len({c >> 8 for c in characters})
    return f"{len(characters)} in {rows} row{'' if rows == 1 else 's'}"


def write_bundle(bundle_tool: str, book: Path, bundle: Path, texts: list[str], work: Path) -> set[int]:
    """Makes a bundle of the book, writes a chapter of each text into it, and returns the characters of the texts."""
    ran = run(bundle_tool, "make", book, bundle, "--written", 1_795_000_000)
    expect(ran.returncode == 0, f"bn-bundle make of {bundle.name} exited with {ran.returncode}")
    characters: set[int] = set()
    for number, text in enumerate(texts):
        chapter = {"state": "whole", "reason": 0, "source_bytes": 10, "languages": [], "sizes": {},
                   "things": [("block", 1, 0, 0, {}), ("text", text.encode()), ("end",)]}
        described = work / f"{bundle.stem}-{number}.txt"
        described.write_bytes(segment_tool.to_text(chapter))
        ran = run(bundle_tool, "write-chapter", bundle, number, described)
        expect(ran.returncode == 0,
               f"write-chapter {number} exited with {ran.returncode} and printed {ran.stderr.decode()!r}")
        characters |= {ord(letter) for letter in text}
    return characters


def figures_line(bundle_tool: str, bundle: Path, image: Path) -> str:
    ran = run(bundle_tool, "figures", bundle, "--fonts", image)
    expect(ran.returncode == 0,
           f"figures of {bundle.name} exited with {ran.returncode} and printed {ran.stderr.decode()!r}")
    lines = [line for line in ran.stdout.decode().splitlines() if line.startswith("characters: ")]
    expect(len(lines) == 1, f"figures of {bundle.name} does not print exactly one characters line: {lines!r}")
    return lines[0]


def main() -> int:
    bundle_tool, font_tool_path = sys.argv[1], sys.argv[2]
    noto, courier = Path(sys.argv[3]).resolve(), Path(sys.argv[4]).resolve()
    work = Path(sys.argv[5])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        files = {"serif regular": noto / "NotoSans-Regular.ttf", "serif italic": noto / "NotoSerif-Italic.ttf",
                 "mono regular": courier / "CourierPrime-Regular.ttf"}
        faces = work / "faces.preset"
        faces.write_text("sizes 22\n" + "".join(f"{face} {path}\n" for face, path in files.items()))
        (work / "asked.preset").write_text(f"characters {ASKED}\n")
        image = work / "asked.bnfn"
        ran = run(font_tool_path, "build", faces, work / "asked.preset", "--out", image)
        expect(ran.returncode == 0, f"bn-font build exited with {ran.returncode} and printed {ran.stderr.decode()!r}")
        fonts = [FontFile(path) for path in files.values()]

        def in_fonts(character: int) -> bool:
            return any(font.has(character) for font in fonts)

        books = epub_tool.books(work)
        bundles = [work / "first.bundle", work / "second.bundle"]
        used = [write_bundle(bundle_tool, books[0], bundles[0], FIRST, work),
                write_bundle(bundle_tool, books[1], bundles[1], SECOND, work)]
        asked = asked_set(ASKED)
        for bundle, characters in zip(bundles, used):
            lacking = {c for c in drawn(characters) if c not in asked or not in_fonts(c)}
            want = (f"characters: {rows_said(characters)}; {len(drawn(characters))} drawn, {len(lacking)} of them in "
                    "no face of the fonts.")
            got = figures_line(bundle_tool, bundle, image)
            expect(got == want, f"figures of {bundle.name} prints {got!r}, expected {want!r}")
            ran = run(bundle_tool, "figures", bundle)
            expect(f"characters: {rows_said(characters)}.\n" in ran.stdout.decode(),
                   f"figures of {bundle.name} with no fonts prints the wrong characters line: "
                   f"{ran.stdout.decode()[-200:]!r}")

        # Both bundles together, as a preset.
        both = used[0] | used[1]
        lacking = {c for c in drawn(both) if c not in asked or not in_fonts(c)}
        ran = run(bundle_tool, "characters", *bundles, "--fonts", image)
        expect(ran.returncode == 0,
               f"bn-bundle characters exited with {ran.returncode} and printed {ran.stderr.decode()!r}")
        said = ran.stdout.decode().splitlines()
        want = [f"# 2 bundles, {len(FIRST) + len(SECOND)} chapters: characters {rows_said(both)}.",
                f"# {len(drawn(both))} drawn, {len(lacking)} of them in no face of {image}: "
                f"{segment_tool.runs_of(lacking)}",
                f"characters {segment_tool.runs_of(drawn(both) | READERS_OWN)}"]
        expect(said == want, f"bn-bundle characters prints\n  " + "\n  ".join(said) + "\nand should print\n  " +
               "\n  ".join(want))

        # An image of exactly those characters lacks only what no font file has.
        library = work / "library.preset"
        library.write_text("\n".join(said) + "\n")
        made = work / "library.bnfn"
        ran = run(font_tool_path, "build", faces, library, "--out", made)
        expect(ran.returncode == 0, f"bn-font build of the library's preset exited with {ran.returncode}")
        for bundle, characters in zip(bundles, used):
            lacking = {c for c in drawn(characters) if not in_fonts(c)}
            got = figures_line(bundle_tool, bundle, made)
            expect(re.search(rf"; {len(drawn(characters))} drawn, {len(lacking)} of them in no face", got) is not None,
                   f"figures of {bundle.name} with the library's image prints {got!r}, "
                   f"and the fonts lack {len(lacking)}")
        expect(not {c for c in drawn(used[0]) if not in_fonts(c)}, "the first bundle has characters no font has")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-bundle and Python agree about the characters of {len(FIRST) + len(SECOND)} chapters in two bundles, "
          "with two fonts images")
    return 0


if __name__ == "__main__":
    sys.exit(main())
