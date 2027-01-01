#!/usr/bin/env python3
"""Tests the small capitals and the old-style figures that bn-font stores in a
fonts image. CTest runs it.

This script compares bn-font with a second parser of the font's substitution
tables, written from the OpenType specification (GSUB, features `smcp` and
`onum`), which shares no code with bn-font. It uses Noto Serif Italic and Noto
Sans Regular, which have both, and Courier Prime as the monospace face, which
has neither. The build downloads the fonts.

The image stores small capitals as U+F761 to U+F77A and old-style figures as
U+F730 to U+F739, where the Adobe Glyph List puts them. Each must have the
advance and the kerning that the font gives its glyph.

usage: font_small_capitals.py BN_FONT COURIER_DIR NOTO_DIR WORK_DIR
"""

from __future__ import annotations

import re
import shutil
import struct
import sys
from pathlib import Path

# Keeps Python from writing compiled copies of font_kerning.py and font_tool.py,
# which this test imports for their readers of a font file and an image.
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True
from font_kerning import Kerning, coverage, quarters, u16  # noqa: E402
from font_tool import FontFile, read_image  # noqa: E402
from support import Failure, expect, run  # noqa: E402

SIZES = (22, 30)
FIRST = 0xF761
FIRST_FIGURE = 0xF730
# For each kind: the feature, the first and the last character that it changes,
# the code point of its first glyph in the image, and its name.
KINDS = ((b"smcp", "a", "z", FIRST, "small capitals"), (b"onum", "0", "9", FIRST_FIGURE, "old-style figures"))
FACES = (("sans", "regular", "NotoSans-Regular.ttf"), ("serif", "italic", "NotoSerif-Italic.ttf"))
BUILD_LINE = re.compile(r"^(\S+) +(\S+) +(\d+) px: .*?(?:; (\d+) small capitals)?(?:; (\d+) old-style figures)?; "
                        r"(?:kerning|no kerning)")
GLYPH_LINE = re.compile(r"^  U\+([0-9A-F]{4,6}): (?:no glyph|glyph (\d+), advance (\d+),)")


def substitutes(font: FontFile, tag: bytes, first: str, last: str) -> dict[int, int]:
    """Returns the glyph that the feature `tag` substitutes for each character
    from `first` to `last`, without the characters that the font lacks or the
    feature does not change.
    """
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
            if gsub[record:record + 4] == tag:
                feature = features + u16(gsub, record + 4)
                wanted.update(u16(gsub, feature + 4 + 2 * i) for i in range(u16(gsub, feature + 2)))
    letters = {letter: font.glyphs[letter] for letter in range(ord(first), ord(last) + 1) if letter in font.glyphs}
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
    """Returns a glyph's width in the font's units. The last width in the table
    applies to all later glyphs.
    """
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
        preset.write_text(faces_text + "small-capitals\noldstyle-figures\n")
        image_path = work / "small.bnfn"
        result = run(tool, "build", str(preset), "--out", str(image_path))
        expect(result.returncode == 0, f"build exited with {result.returncode} and printed {result.stderr!r}")
        said = result.stdout.decode("utf-8").splitlines()
        faces = read_image(image_path.read_bytes())
        # The image has the serif at both sizes, then the sans, and then the
        # monospace face.
        named = [("serif", "italic", FACES[1][2]), ("sans", "regular", FACES[0][2])]
        expect(len(faces) == 2 * len(SIZES) + len(SIZES), f"the image has {len(faces)} faces")
        checked = 0
        for number, face in enumerate(faces):
            line = BUILD_LINE.match(said[number])
            expect(line is not None, f"face {number}: build printed an unexpected line: {said[number]!r}")
            if face.role == 2:
                for _, first, last, at, kind in KINDS:
                    count = ord(last) - ord(first) + 1
                    expect(not any(at <= code < at + count for code in face.by_code),
                           f"face {number}: a monospace face has {kind}")
                expect(line.group(4) is None and line.group(5) is None,
                       f"face {number}: build reports some: {said[number]!r}")
                continue
            role, style, file = named[number // len(SIZES)]
            size = SIZES[number % len(SIZES)]
            font = FontFile(noto / file)
            kerning = Kerning(font)
            for (tag, first, last, at, kind), group in zip(KINDS, (4, 5)):
                what = f"{role} {style} at {size}, {kind}"
                count = ord(last) - ord(first) + 1
                wanted = substitutes(font, tag, first, last)
                expect(len(wanted) == count, f"{what}: the font has substitutes for {len(wanted)} of {first} to {last}")
                mine = {code - at + ord(first): face.by_code[code] for code in face.by_code if at <= code < at + count}
                expect(sorted(mine) == sorted(wanted), f"{what}: the image has substitutes for {sorted(mine)}")
                expect(line.group(group) == str(count), f"{what}: build printed {said[number]!r}")
                drawn_glyphs = [wanted[character] for character in sorted(wanted)]
                capitals = [font.glyphs[code] for code in range(ord("A"), ord("Z") + 1)]
                for character, glyph in sorted(wanted.items()):
                    drawn = mine[character]
                    # The font's width for the glyph, in quarters of a pixel,
                    # rounded to the nearest.
                    advance = (width_of(font, glyph) * size * 4 * 2 + font.units_per_em) // (2 * font.units_per_em)
                    expect(drawn["advance"] == advance,
                           f"{what}: the substitute for {chr(character)} moves the pen {drawn['advance']}, "
                           f"not {advance}")
                    expect(drawn["advance"] != face.by_code[character]["advance"] or
                           drawn["pixels"] != face.by_code[character]["pixels"],
                           f"{what}: the substitute for {chr(character)} is the character's own glyph")
                    # Compares the kerning between this glyph and each glyph of
                    # its kind after it, and between each capital and a small
                    # capital after it.
                    after = kerning.after(glyph, drawn_glyphs)
                    for other in sorted(wanted):
                        units = after.get(wanted[other], 0)
                        expect(face.kern(drawn, mine[other]) == quarters(units, size, font.units_per_em),
                               f"{what}: {chr(character)} and {chr(other)} are kerned differently from the font")
                        checked += 1
                    if tag != b"smcp":
                        continue
                    for capital, capital_glyph in zip(range(ord("A"), ord("Z") + 1), capitals):
                        units = kerning.after(capital_glyph, [glyph]).get(glyph, 0)
                        expect(face.kern(face.by_code[capital], drawn) == quarters(units, size, font.units_per_em),
                               f"{what}: {chr(capital)} and {chr(character)} in small capitals are kerned "
                               "differently from the font")
                        checked += 1

        # `bn-font info` reads the image with the firmware's code.
        for _, first, last, at, kind in KINDS:
            count = ord(last) - ord(first) + 1
            result = run(tool, "info", str(image_path), "--glyphs", f"U+{at:04X}-U+{at + count - 1:04X}")
            expect(result.returncode == 0, f"info exited with {result.returncode}")
            info = result.stdout.decode("utf-8").splitlines()
            found = [GLYPH_LINE.match(line) for line in info if line.startswith("  U+")]
            expect(len(found) == count * len(faces), f"info printed {len(found)} glyph lines for {kind}")
            has = sum(1 for match in found if match and match.group(2) is not None)
            expect(has == count * 2 * len(SIZES), f"info reports {has} {kind}")

        # Without the two lines in the preset, the image must have neither.
        plain = work / "plain.preset"
        plain.write_text(faces_text)
        result = run(tool, "build", str(plain), "--out", str(work / "plain.bnfn"))
        expect(result.returncode == 0, f"build without them exited with {result.returncode}")
        expect(all(not any(FIRST <= code < FIRST + 26 or FIRST_FIGURE <= code < FIRST_FIGURE + 10
                           for code in face.by_code)
                   for face in read_image((work / "plain.bnfn").read_bytes())),
               "an image made without small-capitals or oldstyle-figures has some")
    except Failure as failure:
        print(f"FAILED: {failure}")
        return 1
    print(f"small capitals and old-style figures: 26 and 10 in each of {2 * len(SIZES)} faces, {checked} pairs "
          "kerned as the fonts kern them")
    return 0


if __name__ == "__main__":
    sys.exit(main())
