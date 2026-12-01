#!/usr/bin/env python3
"""End-to-end check of the small capitals bn-font puts in a fonts image, run by CTest.

The unit tests give the reader of a font's small capitals tables written
for it. Here bn-font is set beside a second reading, which shares none of
its code, of two real fonts that have small capitals, which the build
downloads: Noto Serif Italic and Noto Sans Regular; and Courier Prime,
which has none.

  - The fonts' own tables are read here from the description of their
    layout (GSUB of the OpenType specification): the lookups of `smcp`, the
    single substitutions among them, and what each makes of the glyphs of a
    to z, a lookup at a time.
  - `bn-font build` makes an image of the two, and of Courier Prime as the
    monospace face, at two sizes, with `small-capitals`: each face of the
    serif and the sans has the characters U+F761 to U+F77A, one for each
    letter, as the Adobe Glyph List has them, and says so; the monospace
    face has none.
  - Each small capital moves the pen as far as the font's width for its
    glyph comes to at the face's size, in quarters of a pixel, and is
    kerned with every other, and with every capital before it, by what
    font_kerning.py's reading of the font's tables comes to.
  - Made without `small-capitals`, an image has none.
  - `bn-font info --glyphs`, which reads the image by the code the firmware
    reads it with, finds each.

usage: font_small_capitals.py BN_FONT COURIER_DIR NOTO_DIR WORK_DIR
"""

from __future__ import annotations

import re
import shutil
import struct
import sys
from pathlib import Path

# The other tests' readers of a font file and of an image are used here, and
# nothing is to be left beside them in the source tree for that.
sys.dont_write_bytecode = True
from font_kerning import Kerning, coverage, quarters, u16  # noqa: E402
from font_tool import Failure, FontFile, expect, read_image, run  # noqa: E402

SIZES = (22, 30)
FIRST = 0xF761
FACES = (("sans", "regular", "NotoSans-Regular.ttf"), ("serif", "italic", "NotoSerif-Italic.ttf"))
BUILD_LINE = re.compile(r"^(\S+) +(\S+) +(\d+) px: .*?(?:; (\d+) small capitals)?; (?:kerning|no kerning)")
GLYPH_LINE = re.compile(r"^  U\+([0-9A-F]{4,6}): (?:no glyph|glyph (\d+), advance (\d+),)")


def small_capitals(font: FontFile) -> dict[int, int]:
    """The glyph the font's `smcp` makes of each of a to z that it has a glyph for and changes."""
    gsub = font.tables["GSUB"]
    scripts, features, lookups = u16(gsub, 4), u16(gsub, 6), u16(gsub, 8)
    wanted = set()
    for s in range(u16(gsub, scripts)):
        script = scripts + u16(gsub, scripts + 2 + 6 * s + 4)
        if u16(gsub, script) == 0:
            continue
        language = script + u16(gsub, script)
        for f in range(u16(gsub, language + 4)):
            record = features + 2 + 6 * u16(gsub, language + 6 + 2 * f)
            if gsub[record:record + 4] == b"smcp":
                feature = features + u16(gsub, record + 4)
                wanted.update(u16(gsub, feature + 4 + 2 * i) for i in range(u16(gsub, feature + 2)))
    letters = {letter: font.glyphs[letter] for letter in range(ord("a"), ord("z") + 1) if letter in font.glyphs}
    now = dict(letters)
    for index in sorted(wanted):
        at = lookups + u16(gsub, lookups + 2 + 2 * index)
        kind, _, count = struct.unpack_from(">HHH", gsub, at)
        taken = set()
        for i in range(count):
            sub = at + u16(gsub, at + 6 + 2 * i)
            sub_kind = kind
            if kind == 7:
                sub_kind = u16(gsub, sub + 2)
                sub += struct.unpack_from(">I", gsub, sub + 4)[0]
            if sub_kind != 1:
                continue
            form = u16(gsub, sub)
            covered = coverage(gsub, sub + u16(gsub, sub + 2))
            for letter, glyph in now.items():
                if letter in taken or glyph not in covered:
                    continue
                taken.add(letter)
                if form == 1:
                    now[letter] = (glyph + u16(gsub, sub + 4)) & 0xFFFF
                else:
                    now[letter] = u16(gsub, sub + 6 + 2 * covered.index(glyph))
    return {letter: glyph for letter, glyph in now.items() if glyph != letters[letter]}


def width_of(font: FontFile, glyph: int) -> int:
    """A glyph's width in the font's units: the last width given stands for the glyphs after it."""
    return font.widths[glyph] if glyph < len(font.widths) else font.widths[-1]


def main() -> int:
    if len(sys.argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    courier, noto, work = Path(sys.argv[2]).resolve(), Path(sys.argv[3]).resolve(), Path(sys.argv[4]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        faces_text = (f"sizes {' '.join(str(size) for size in SIZES)}\ncharacters U+0020-U+007E\n" +
                      "".join(f"{role} {style} {noto / file}\n" for role, style, file in FACES) +
                      f"mono regular {courier / 'CourierPrime-Regular.ttf'}\n")
        preset = work / "small.preset"
        preset.write_text(faces_text + "small-capitals\n")
        image_path = work / "small.bnfn"
        result = run(tool, "build", str(preset), "--out", str(image_path))
        expect(result.returncode == 0, f"build ended with {result.returncode} and said {result.stderr!r}")
        said = result.stdout.decode("utf-8").splitlines()
        faces = read_image(image_path.read_bytes())
        # The serif and the sans, each at both sizes, in that order, and
        # then the monospace face.
        named = [("serif", "italic", FACES[1][2]), ("sans", "regular", FACES[0][2])]
        expect(len(faces) == 2 * len(SIZES) + len(SIZES), f"the image has {len(faces)} faces")
        checked = 0
        for number, face in enumerate(faces):
            line = BUILD_LINE.match(said[number])
            expect(line is not None, f"face {number}: build's line: {said[number]!r}")
            if face.role == 2:
                expect(not any(FIRST <= code < FIRST + 26 for code in face.by_code),
                       f"face {number}: a monospace face has small capitals")
                expect(line.group(4) is None, f"face {number}: build says it has small capitals: {said[number]!r}")
                continue
            role, style, file = named[number // len(SIZES)]
            size = SIZES[number % len(SIZES)]
            what = f"{role} {style} at {size}"
            font = FontFile(noto / file)
            wanted = small_capitals(font)
            expect(len(wanted) == 26, f"{what}: the font has small capitals for {len(wanted)} of a to z")
            mine = {code - FIRST + ord("a"): face.by_code[code] for code in face.by_code if FIRST <= code < FIRST + 26}
            expect(sorted(mine) == sorted(wanted), f"{what}: the image has small capitals for {sorted(mine)}")
            expect(line.group(4) == "26", f"{what}: build said {said[number]!r}")
            kerning = Kerning(font)
            smalls = [wanted[letter] for letter in sorted(wanted)]
            capitals = [font.glyphs[code] for code in range(ord("A"), ord("Z") + 1)]
            for letter, glyph in sorted(wanted.items()):
                drawn = mine[letter]
                # As far as the font's width for its glyph, in quarters of a
                # pixel, to the nearest.
                advance = (width_of(font, glyph) * size * 4 * 2 + font.units_per_em) // (2 * font.units_per_em)
                expect(drawn["advance"] == advance,
                       f"{what}: the small capital of {chr(letter)} moves the pen {drawn['advance']}, not {advance}")
                expect(drawn["advance"] != face.by_code[letter]["advance"] or
                       drawn["pixels"] != face.by_code[letter]["pixels"],
                       f"{what}: the small capital of {chr(letter)} is the letter's own glyph")
                # Kerned with every small capital after it, and after every
                # capital, as the font kerns them.
                after = kerning.after(glyph, smalls)
                for other in sorted(wanted):
                    units = after.get(wanted[other], 0)
                    expect(face.kern(drawn, mine[other]) == quarters(units, size, font.units_per_em),
                           f"{what}: {chr(letter)} and {chr(other)} in small capitals are kerned otherwise")
                    checked += 1
                for capital, capital_glyph in zip(range(ord("A"), ord("Z") + 1), capitals):
                    units = kerning.after(capital_glyph, [glyph]).get(glyph, 0)
                    expect(face.kern(face.by_code[capital], drawn) == quarters(units, size, font.units_per_em),
                           f"{what}: {chr(capital)} and {chr(letter)} in small capitals are kerned otherwise")
                    checked += 1

        # What the reader of the image finds, as the firmware reads it.
        result = run(tool, "info", str(image_path), "--glyphs", f"U+{FIRST:04X}-U+{FIRST + 25:04X}")
        expect(result.returncode == 0, f"info ended with {result.returncode}")
        info = result.stdout.decode("utf-8").splitlines()
        found = [GLYPH_LINE.match(line) for line in info if line.startswith("  U+")]
        expect(len(found) == 26 * len(faces), f"info said {len(found)} lines of glyphs")
        has = sum(1 for match in found if match and match.group(2) is not None)
        expect(has == 26 * 2 * len(SIZES), f"info found {has} small capitals")

        # Without the line, none.
        plain = work / "plain.preset"
        plain.write_text(faces_text)
        result = run(tool, "build", str(plain), "--out", str(work / "plain.bnfn"))
        expect(result.returncode == 0, f"build without small capitals ended with {result.returncode}")
        expect(all(not any(FIRST <= code < FIRST + 26 for code in face.by_code)
                   for face in read_image((work / "plain.bnfn").read_bytes())),
               "an image made without small-capitals has some")
    except Failure as failure:
        print(f"FAILED: {failure}")
        return 1
    print(f"small capitals: 26 in each of {2 * len(SIZES)} faces, {checked} pairs kerned as the fonts kern them")
    return 0


if __name__ == "__main__":
    sys.exit(main())
