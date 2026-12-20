#!/usr/bin/env python3
"""End-to-end check of the outlines `bn-font` puts in a fonts image, and of a letter filled from one, run by CTest.

The unit tests state what the code that reads an outline and the code that
fills a letter produce for outlines written for them. Here the test follows
the whole path, from real fonts, and compares each step with a second
implementation that shares none of the code:

  - `bn-font build` with `outlines capitals` must make an image with a face
    of outlines for each style of a serif and a sans, and none for a
    monospace face; without that line, it must make an image with none.
  - This test parses the image from the description of its layout: the
    records of its faces of outlines, which follow its faces' records, and
    each one's ranges, glyphs and outlines, which must lie inside the image;
    and it reads every outline from the description of the outline format.
  - This test also parses the font files, as far as their outlines (`glyf`,
    with `loca`, `head`, `hhea`, `hmtx` and `OS/2`): a glyph's points in the
    image are the font's own, point for point and each of the same kind, with
    this test computing the points of a glyph composed of other glyphs; the
    glyph's advance is the font's; and the face's metrics are the font's.
  - Which characters have outlines: the capitals of the Latin, Greek and
    Cyrillic alphabets according to Python's own Unicode tables, the marks
    that may stand before a drop cap, and the digits, of those that the font
    has glyphs for.
  - `bn-font info --outlines`, which reads the image with the code that the
    firmware reads it with, must report for each character what this test
    reads from the bytes.
  - `bn-font letter`, which fills a letter with the code that the firmware
    fills one with, compared with FreeType's own drawing of the same
    character from the font file at the same size: no pixel differs from
    FreeType's by more than one level of ink, and few differ by that much;
    its picture is as high as the font's capitals at that size; and filling
    it a row at a time gives the same result.

usage: font_outlines.py BN_FONT COURIER_PRIME_DIR NOTO_DIR WORK_DIR
"""

from __future__ import annotations

import re
import shutil
import struct
import sys
import unicodedata
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from font_tool import FontFile, check_layout_checksum  # noqa: E402  (found through the path set just above)
from support import Failure, expect, run  # noqa: E402

MARKS = (0x22, 0x27, 0xA1, 0xAB, 0xBB, 0xBF, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2039, 0x203A)


def capitals() -> set[int]:
    """What `outlines capitals` names, from Python's own tables."""
    letters = {code for first, last in ((0x41, 0x24F), (0x370, 0x52F)) for code in range(first, last + 1)
               if unicodedata.category(chr(code)) in ("Lu", "Lt")}
    return letters | set(MARKS) | set(range(0x30, 0x3A))


# ---- A font file's outlines ----

class Outlines:
    """The outlines of a TrueType file, read by a plain parser."""

    def __init__(self, font: FontFile):
        tables = font.tables
        self.glyf = tables["glyf"]
        count = struct.unpack_from(">H", tables["maxp"], 4)[0]
        long_offsets = struct.unpack_from(">h", tables["head"], 50)[0] != 0
        loca = tables["loca"]
        self.offsets = [struct.unpack_from(">I", loca, 4 * i)[0] if long_offsets
                        else 2 * struct.unpack_from(">H", loca, 2 * i)[0] for i in range(count + 1)]
        self.ascent, self.descent = struct.unpack_from(">hh", tables["hhea"], 4)
        os2 = tables["OS/2"]
        version = struct.unpack_from(">H", os2, 0)[0]
        self.x_height, self.cap_height = struct.unpack_from(">hh", os2, 86) if version >= 2 else (0, 0)
        self.not_read = 0  # Composite glyphs built in a way that this class does not handle.

    def contours(self, glyph: int, depth: int = 0) -> list[list[tuple[int, int, int]]] | None:
        """A glyph's contours, each point as (x, y, kind): 0 on the outline, 1 a curve's control point. None for a
        composite glyph built in a way that this class does not handle."""
        data = self.glyf[self.offsets[glyph]:self.offsets[glyph + 1]]
        if not data:
            return []
        count = struct.unpack_from(">h", data, 0)[0]
        if count >= 0:
            ends = struct.unpack_from(f">{count}H", data, 10)
            at = 10 + 2 * count
            at += 2 + struct.unpack_from(">H", data, at)[0]
            points = ends[-1] + 1 if count else 0
            flags = []
            while len(flags) < points:
                flag = data[at]
                at += 1
                flags.append(flag)
                if flag & 8:
                    flags += [flag] * data[at]
                    at += 1
            coordinates = []
            for short, same in ((2, 0x10), (4, 0x20)):
                value = 0
                along = []
                for flag in flags:
                    if flag & short:
                        value += data[at] if flag & same else -data[at]
                        at += 1
                    elif not flag & same:
                        value += struct.unpack_from(">h", data, at)[0]
                        at += 2
                    along.append(value)
                coordinates.append(along)
            out = []
            first = 0
            for end in ends:
                out.append([(coordinates[0][i], coordinates[1][i], 0 if flags[i] & 1 else 1)
                            for i in range(first, end + 1)])
                first = end + 1
            return out
        # A composite of other glyphs, each offset by some amount.
        if depth > 4:
            return None
        out = []
        at = 10
        while True:
            flags, part = struct.unpack_from(">HH", data, at)
            at += 4
            if flags & 1:
                dx, dy = struct.unpack_from(">hh", data, at)
                at += 4
            else:
                dx, dy = struct.unpack_from(">bb", data, at)
                at += 2
            # Only parts placed by an offset, and not scaled or rotated.
            if not flags & 2 or flags & (0x08 | 0x40 | 0x80):
                return None
            inner = self.contours(part, depth + 1)
            if inner is None:
                return None
            out += [[(x + dx, y + dy, kind) for x, y, kind in contour] for contour in inner]
            if not flags & 0x20:
                return out


# ---- The image's faces of outlines ----

def read_number(data: bytes, at: int) -> tuple[int, int]:
    value = shift = 0
    for _ in range(3):
        byte = data[at]
        at += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return value, at
    raise Failure("an outline has a number longer than three bytes")


def unfolded(value: int) -> int:
    return value // 2 if value % 2 == 0 else -(value // 2) - 1


def read_outline(data: bytes) -> list[list[tuple[int, int, int]]]:
    """An outline's contours, read from the description of the outline format."""
    if not data:
        return []
    contours, at = read_number(data, 0)
    out = []
    x = y = 0
    for _ in range(contours):
        points, at = read_number(data, at)
        contour = []
        for _ in range(points):
            across, at = read_number(data, at)
            up, at = read_number(data, at)
            x += unfolded(across >> 2)
            y += unfolded(up)
            expect(across & 3 != 3, "an outline has a point of kind 3, which is no kind")
            contour.append((x, y, across & 3))
        out.append(contour)
    expect(at == len(data), f"reading an outline of {len(data)} bytes consumes {at}")
    return out


def read_outline_faces(image: bytes) -> list[dict]:
    expect(image[:4] == b"BNFN" and image[4] == 2, "the file is not a fonts image")
    faces, length, count = struct.unpack_from("<HIH", image, 6)
    expect(length == len(image), "the image's header states a length other than the image's")
    check_layout_checksum(image)
    out = []
    for number in range(count):
        record = 16 + faces * 48 + number * 36
        (role, style, units, ascent, descent, cap_height, x_height, ranges, ranges_at, glyphs, glyphs_at, outlines_at,
         outline_bytes) = struct.unpack_from("<BBHhhHHIIIIII", image, record)
        expect(ranges_at + 12 * ranges <= len(image) and glyphs_at + 8 * glyphs <= len(image) and
               outlines_at + outline_bytes <= len(image), "an outline face has a table outside the image")
        face = {"role": role, "style": style, "units": units, "ascent": ascent, "descent": descent,
                "cap_height": cap_height, "x_height": x_height, "glyphs": glyphs, "by_code": {}}
        last = -1
        numbered = 0
        for i in range(ranges):
            first, length, glyph = struct.unpack_from("<III", image, ranges_at + 12 * i)
            expect(first > last and glyph == numbered and length > 0,
                   "ranges are empty or out of order, or their glyphs are not consecutive")
            for code in range(first, first + length):
                advance, size, at = struct.unpack_from("<HHI", image, glyphs_at + 8 * (glyph + code - first))
                expect(at + size <= outline_bytes, "an outline lies outside its face's outlines")
                face["by_code"][code] = (glyph + code - first, advance,
                                         image[outlines_at + at:outlines_at + at + size])
            last = first + length - 1
            numbered += length
        expect(numbered == glyphs, f"an outline face's ranges hold {numbered} glyphs, and the face has {glyphs}")
        out.append(face)
    return out


def read_pgm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    kind, size, most, pixels = data.split(b"\n", 3)
    expect(kind == b"P5" and most == b"255", f"{path.name} is not a grayscale PGM picture")
    width, height = (int(word) for word in size.split())
    expect(len(pixels) == width * height, f"{path.name} does not hold as many pixels as its header states")
    return width, height, pixels


def main() -> int:
    if len(sys.argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    courier, noto, work = Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        files = {(0, 0): noto / "NotoSerif-Italic.ttf", (0, 1): courier / "CourierPrime-Bold.ttf",
                 (1, 0): noto / "NotoSans-Regular.ttf", (2, 0): courier / "CourierPrime-Regular.ttf"}
        names = {0: "serif", 1: "sans", 2: "mono"}
        styles = {0: "regular", 1: "bold"}
        faces_text = "".join(f"{names[role]} {styles[style]} {path}\n" for (role, style), path in files.items())
        preset = work / "outlines.preset"
        preset.write_text("sizes 20\ncharacters U+0041-U+005A\n" + faces_text + "outlines capitals\n")
        image_path = work / "outlines.bnfn"
        result = run(tool, "build", str(preset), "--out", str(image_path))
        expect(result.returncode == 0, f"build exited with {result.returncode} and printed {result.stderr.decode()!r}")
        said = result.stdout.decode().splitlines()
        image = image_path.read_bytes()
        faces = read_outline_faces(image)

        # A face of outlines for each face but the monospace one, in the
        # order of role and style.
        expect([(face["role"], face["style"]) for face in faces] == [(0, 0), (0, 1), (1, 0)],
               f"the outline faces are {[(face['role'], face['style']) for face in faces]}")
        wanted = capitals()
        expect(len(wanted) == 458, f"Python has {len(wanted)} capitals, marks and digits")
        checked = put_together = 0
        for face in faces:
            what = f"{names[face['role']]} {styles[face['style']]}"
            font = FontFile(files[(face["role"], face["style"])])
            outlines = Outlines(font)
            expect(face["units"] == font.units_per_em, f"{what}: {face['units']} units per em, not the font's")
            expect((face["ascent"], face["descent"]) == (outlines.ascent, -outlines.descent),
                   f"{what}: ascent {face['ascent']} and descent {face['descent']}, and the font's are "
                   f"{outlines.ascent} and {outlines.descent}")
            expect(outlines.cap_height > 0 and (face["cap_height"], face["x_height"]) ==
                   (outlines.cap_height, outlines.x_height),
                   f"{what}: capitals {face['cap_height']} and x-height {face['x_height']}, and the font's are "
                   f"{outlines.cap_height} and {outlines.x_height}")
            has = {code for code in wanted if font.glyphs.get(code, 0) != 0}
            expect(set(face["by_code"]) == has, f"{what}: outlines for {len(face['by_code'])} characters, and the "
                   f"font has {len(has)} of those requested; the sets differ in "
                   f"{sorted(set(face['by_code']) ^ has)[:8]}")
            line = next((line for line in said if line.startswith(f"{names[face['role']]:<8} {styles[face['style']]:<11} "
                                                                  "outlines:")), "")
            expect(f" {len(has)} glyphs ({len(wanted) - len(has)} lacking, 0 left out), " in line and
                   f"; {face['units']} units to the em, ascent {face['ascent']}, descent {face['descent']}, cap height "
                   f"{face['cap_height']}, x-height {face['x_height']}" in line, f"{what}: build printed {line!r}")
            for code, (glyph, advance, outline) in sorted(face["by_code"].items()):
                font_glyph = font.glyphs[code]
                expect(advance == font.widths[min(font_glyph, len(font.widths) - 1)],
                       f"{what}: U+{code:04X} moves the pen {advance}, not the font's width")
                mine = read_outline(outline)
                theirs = outlines.contours(font_glyph)
                if theirs is None:
                    outlines.not_read += 1
                    continue
                expect(mine == theirs, f"{what}: the outline of U+{code:04X} differs from the font's: "
                       f"{mine[:1]} and {theirs[:1]}")
                checked += 1
                glyph_data = outlines.glyf[outlines.offsets[font_glyph]:outlines.offsets[font_glyph + 1]]
                put_together += 1 if glyph_data and struct.unpack_from(">h", glyph_data, 0)[0] < 0 else 0
            expect(outlines.not_read * 10 <= len(has), f"{what}: {outlines.not_read} glyphs of {len(has)} are "
                   "composites that this test cannot read")

            # What bn-font reports about some of them, reading the image as
            # the firmware does.
            some = sorted(face["by_code"])[::37] + [0x61]
            result = run(tool, "info", str(image_path), "--outlines", *[f"U+{code:04X}" for code in some])
            expect(result.returncode == 0, f"info --outlines exited with {result.returncode}")
            text = result.stdout.decode()
            begins = text.index(f"{names[face['role']]:<8} {styles[face['style']]:<11} outlines:")
            lines = text[begins:].splitlines()
            expect(f" {face['glyphs']} glyphs; {face['units']} units to the em, " in lines[0],
                   f"info printed {lines[0]!r}")
            for code, line in zip(some, lines[1:]):
                if code not in face["by_code"]:
                    expect(line == f"  U+{code:04X}: no outline", f"info printed {line!r}")
                    continue
                glyph, advance, outline = face["by_code"][code]
                points = [point for contour in read_outline(outline) for point in contour]
                box = (f"from {min(x for x, _, _ in points)},{min(y for _, y, _ in points)} to "
                       f"{max(x for x, _, _ in points)},{max(y for _, y, _ in points)}")
                expect(line == f"  U+{code:04X}: glyph {glyph}, advance {advance}, outline {len(outline)} bytes, "
                       f"{len(points)} points, {box}", f"info printed {line!r}")
        expect(checked > 600 and put_together > 100, f"{checked} outlines compared with the fonts' own, {put_together} "
               "of them composites")

        # A letter, filled as the firmware fills one, compared with
        # FreeType's drawing of it.
        letters = 0
        for (role, style), code, size in (((0, 0), 0x54, "87.5"), ((0, 0), 0x51, "141"), ((0, 1), 0x42, "60"),
                                          ((1, 0), 0x57, "112.25"), ((1, 0), 0xC9, "150"), ((1, 0), 0x201C, "95"),
                                          ((0, 0), 0x416, "133")):
            out = work / f"letter-{role}-{style}-{code:04X}.pgm"
            result = run(tool, "letter", str(image_path), names[role], styles[style], f"U+{code:04X}", size, str(out),
                         "--against", str(files[(role, style)]))
            expect(result.returncode == 0, f"letter U+{code:04X} exited with {result.returncode} and printed "
                   f"{result.stderr.decode()!r}")
            text = result.stdout.decode()
            found = re.search(r"advance (\d+), picture (\d+) by (\d+), left (-?\d+), top (-?\d+), ink (\d+); "
                              r"cap height (\d+) 64ths of a pixel\n.*\ncompared with FreeType's rendering: (\d+) pixels the "
                              r"same, (\d+) one ink level apart, (\d+) more than one\n", text)
            expect(found is not None, f"letter printed {text!r}")
            advance, width, height, left, top, ink, cap, same, by_one, by_more = (int(group) for group in found.groups())
            expect(by_more == 0 and by_one * 20 <= same and same > 500, f"U+{code:04X} at {size}: {same} pixels match "
                   f"FreeType's, {by_one} differ by one level, {by_more} by more")
            # The picture that it writes is the one that it reports.
            wide, high, pixels = read_pgm(out)
            expect((wide, high) == (width, height) and sum((255 - pixel) // 85 for pixel in pixels) == ink and
                   set(pixels) <= {0, 85, 170, 255},
                   f"U+{code:04X}: the picture, {wide} by {high}, differs from what letter reports")
            face = next(face for face in faces if (face["role"], face["style"]) == (role, style))
            font_advance = face["by_code"][code][1]
            expect(advance == (font_advance * float(size) * 4 / face["units"] + 0.5) // 1,
                   f"U+{code:04X} at {size} moves the pen {advance} quarters")
            expect(cap == int(face["cap_height"] * float(size) * 64 / face["units"]),
                   f"letter reports capitals {cap} 64ths high, not the face's")
            if code in (0x54, 0x42, 0x57):
                # A capital with a flat top and foot is as high as the
                # face's capitals, to the pixel above.
                expect(0 <= height * 64 - cap < 2 * 64 and top == height, f"U+{code:04X} at {size} is {height} high, "
                       f"its top {top} above the baseline, and capitals are {cap} 64ths")
            # And the same a row at a time.
            again = work / "again.pgm"
            result = run(tool, "letter", str(image_path), names[role], styles[style], f"U+{code:04X}", size,
                         str(again), "--rows", "1")
            expect(result.returncode == 0 and again.read_bytes() == out.read_bytes(),
                   f"U+{code:04X} at {size} differs when letter fills it a row at a time")
            letters += 1

        # bn-font rejects what it cannot do, and reports why.
        result = run(tool, "letter", str(image_path), "mono", "regular", "U+0041", "100", str(work / "none.pgm"))
        expect(result.returncode == 1 and b"no outline" in result.stderr,
               f"letter of a monospace face does not report no outline: {result.stderr!r}")
        result = run(tool, "letter", str(image_path), "serif", "regular", "U+0061", "100", str(work / "none.pgm"))
        expect(result.returncode == 1 and b"no outline" in result.stderr,
               f"letter of a lowercase letter does not report no outline: {result.stderr!r}")
        result = run(tool, "letter", str(image_path), "serif", "regular", "U+0057", "900", str(work / "none.pgm"))
        expect(result.returncode == 1 and b"too large" in result.stderr,
               f"letter of a size too large does not report it: {result.stderr!r}")
        for wrong in (["serif", "regular", "U+0041", "100"], ["serif", "slanted", "U+0041", "100", "x.pgm"],
                      ["serif", "regular", "U+0041-U+0042", "100", "x.pgm"], ["serif", "regular", "U+0041", "0", "x.pgm"],
                      ["serif", "regular", "U+0041", "ten", "x.pgm"]):
            result = run(tool, "letter", str(image_path), *wrong)
            expect(result.returncode == 1 and b"usage: " in result.stderr,
                   f"letter {wrong} exited with {result.returncode} and no usage")

        # Without `outlines`, an image has no outlines, and bn-font mentions none.
        plain = work / "plain.preset"
        plain.write_text("sizes 20\ncharacters U+0041-U+005A\n" + faces_text)
        result = run(tool, "build", str(plain), "--out", str(work / "plain.bnfn"))
        expect(result.returncode == 0 and b"outlines" not in result.stdout,
               "build with no outlines requested fails or reports outlines")
        without = (work / "plain.bnfn").read_bytes()
        expect(read_outline_faces(without) == [] and without[12:14] == bytes(2),
               "an image built with no outlines requested has some")
        result = run(tool, "info", str(work / "plain.bnfn"))
        expect(result.returncode == 0 and b"outlines" not in result.stdout,
               "info of an image with no outlines fails or reports outlines")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-font and Python agree about {checked} outlines of {len(faces)} faces, {put_together} of them "
          f"composites; and {letters} letters filled from them match FreeType's to within one ink level.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
