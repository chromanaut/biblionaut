#!/usr/bin/env python3
"""Tests bn-font, and with it the font builder and the reader of a fonts image.
CTest runs it.

This script compares bn-font with a second reading of a real font, Courier
Prime, which the build downloads. The second reading shares no code with
bn-font:

- It parses the image that `bn-font build` writes, and checks that its tables
  lie inside it, in order, and do not overlap.
- It parses the font file. The image must have the font's characters, with the
  font's widths, underline, and strike-out at each size.
- `bn-font info`, which reads the image with the firmware's code, must report
  what the image's bytes hold.
- It computes the sizes that `bn-font sizes` reports for other encodings of the
  bitmaps. Python's zlib may be another version than bn-font's, so a size with
  DEFLATE may differ by up to a fiftieth.

The script does not check that a bitmap shows the right letter. A person has to
judge that. It checks only what is true of any font, such as that a bold face
has more ink than a regular one.

It also checks that the build pins (third_party/fonts) every font file that the
repository's presets and the built-in pack's script fonts name, and no other
file. font_kerning.py and font_ligatures.py test fonts that have kerning and
ligatures, which Courier Prime lacks.

usage: font_tool.py BN_FONT FONT_DIR WORK_DIR SOURCE_DIR
"""

from __future__ import annotations

import math
import re
import shutil
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Keeps Python from writing compiled copies of the tests' modules.

from support import Failure, expect, run  # noqa: E402

SIZES = (13, 22, 37)
# ASCII, Latin-1, some Greek, dashes, quotation marks, and the private use area,
# in which the font has no glyphs.
CHARACTERS = ((0x20, 0x7E), (0xA0, 0xFF), (0x391, 0x3A9), (0x2010, 0x2026), (0xE000, 0xE003))
FILES = (("regular", 0, "CourierPrime-Regular.ttf"), ("bold", 1, "CourierPrime-Bold.ttf"))


# ---- The font file ----


class FontFile:
    """A TrueType file's characters, widths, and lines, parsed directly from its
    bytes.
    """

    def __init__(self, path: Path):
        data = path.read_bytes()
        count = struct.unpack_from(">H", data, 4)[0]
        tables = {}
        for i in range(count):
            tag, _, offset, length = struct.unpack_from(">4sIII", data, 12 + 16 * i)
            tables[tag.decode("ascii")] = data[offset:offset + length]
        self.tables = tables
        self.units_per_em = struct.unpack_from(">H", tables["head"], 18)[0]
        widths_given = struct.unpack_from(">H", tables["hhea"], 34)[0]
        hmtx = tables["hmtx"]
        self.widths = [struct.unpack_from(">H", hmtx, 4 * i)[0] for i in range(widths_given)]
        # The top of each line above the baseline, and its thickness, in the
        # font's units.
        self.underline = struct.unpack_from(">hh", tables["post"], 8)
        size, top = struct.unpack_from(">hh", tables["OS/2"], 26)
        self.strikeout = (top, size)
        self.glyphs: dict[int, int] = {}
        self.read_cmap(tables["cmap"])

    def read_cmap(self, cmap: bytes) -> None:
        count = struct.unpack_from(">H", cmap, 2)[0]
        # Prefers a table for every Unicode plane (format 12) to a table for
        # only the first plane (format 4).
        best = None
        for i in range(count):
            platform, encoding, offset = struct.unpack_from(">HHI", cmap, 4 + 8 * i)
            form = struct.unpack_from(">H", cmap, offset)[0]
            unicode = platform == 0 or (platform == 3 and encoding in (1, 10))
            if unicode and form in (4, 12) and (best is None or form > best[0]):
                best = (form, offset)
        expect(best is not None, "the font has no Unicode character table in a format this test reads")
        form, at = best
        if form == 12:
            groups = struct.unpack_from(">I", cmap, at + 12)[0]
            for i in range(groups):
                first, last, glyph = struct.unpack_from(">III", cmap, at + 16 + 12 * i)
                for code in range(first, last + 1):
                    self.glyphs[code] = glyph + code - first
            return
        segments = struct.unpack_from(">H", cmap, at + 6)[0] // 2
        ends = at + 14
        starts = ends + 2 * segments + 2
        deltas = starts + 2 * segments
        offsets = deltas + 2 * segments
        for i in range(segments):
            end = struct.unpack_from(">H", cmap, ends + 2 * i)[0]
            start = struct.unpack_from(">H", cmap, starts + 2 * i)[0]
            delta = struct.unpack_from(">H", cmap, deltas + 2 * i)[0]
            offset = struct.unpack_from(">H", cmap, offsets + 2 * i)[0]
            for code in range(start, end + 1):
                if code == 0xFFFF:
                    continue
                if offset == 0:
                    glyph = (code + delta) & 0xFFFF
                else:
                    glyph = struct.unpack_from(">H", cmap, offsets + 2 * i + offset + 2 * (code - start))[0]
                    if glyph != 0:
                        glyph = (glyph + delta) & 0xFFFF
                self.glyphs[code] = glyph

    def has(self, code: int) -> bool:
        return self.glyphs.get(code, 0) != 0

    def line_at(self, line: tuple[int, int], size: int) -> tuple[int, int]:
        """Returns the top and the thickness of one of the font's lines, in
        pixels at `size`.
        """
        top, thickness = line
        if thickness <= 0:
            return (0, 0)
        return (math.floor(top * size / self.units_per_em + 0.5),
                max(1, math.floor(thickness * size / self.units_per_em + 0.5)))

    def width(self, code: int) -> int:
        """Returns a character's width in the font's units. The last width in
        `hmtx` applies to all later glyphs.
        """
        glyph = self.glyphs.get(code, 0)
        return self.widths[min(glyph, len(self.widths) - 1)]


# ---- The image ----


class ImageFace:
    def __init__(self, image: bytes, number: int):
        record = 16 + 48 * number
        (self.role, self.style, self.size, self.ascent, self.descent, self.line, self.x_height, range_count,
         ranges_at, self.glyph_count, glyphs_at, pictures_at, picture_bytes, kerning_at, self.kern_firsts,
         self.kern_seconds, ligature_count, moves, ligatures_at) = struct.unpack_from(
             "<BBHhhHHIIIIIIIBBBBI", image, record)
        what = f"face {number}"
        # A glyph record has 14 bytes if the face stores how far each side of a
        # glyph moved, and otherwise 12.
        expect(moves in (0, 1), f"{what}: its flag for stored moves is {moves}, not 0 or 1")
        self.moves = moves == 1
        glyph_bytes = GLYPH_BYTES + 2 if self.moves else GLYPH_BYTES
        # The kerning table, if the face has one, lies between the glyph records
        # and the bitmaps.
        kerning_bytes = self.kern_firsts * self.kern_seconds
        if kerning_bytes:
            expect(glyphs_at + glyph_bytes * self.glyph_count <= kerning_at and
                   kerning_at + kerning_bytes <= pictures_at,
                   f"{what}: its kerning table does not lie between its glyph records and its pictures")
        else:
            expect((kerning_at, self.kern_firsts, self.kern_seconds) == (0, 0, 0),
                   f"{what}: it has kerning classes and no kerning table, or a table with no classes")
        self.kerning = struct.unpack_from(f"<{kerning_bytes}b", image, kerning_at)
        # The list of ligatures, if the face has one, lies between the kerning
        # table and the bitmaps. An entry has the glyphs that the ligature joins
        # and the glyph that replaces them. The third glyph is 0 for a ligature
        # of two.
        if ligature_count:
            expect(max(glyphs_at + glyph_bytes * self.glyph_count, kerning_at + kerning_bytes) <= ligatures_at and
                   ligatures_at + 8 * ligature_count <= pictures_at,
                   f"{what}: its ligature list does not lie between its other tables and its pictures")
        else:
            expect(ligatures_at == 0, f"{what}: it has an offset for a ligature list and no ligatures")
        self.ligatures = [struct.unpack_from("<HHHH", image, ligatures_at + 8 * i) for i in range(ligature_count)]
        for first, second, third, stands in self.ligatures:
            expect(0 < first < self.glyph_count and 0 < second < self.glyph_count and third < self.glyph_count and
                   0 < stands < self.glyph_count, f"{what}: a ligature names a glyph that the face does not have")
        expect(ranges_at + 12 * range_count <= len(image), f"{what}: its ranges run outside the image")
        expect(glyphs_at + glyph_bytes * self.glyph_count <= len(image),
               f"{what}: its glyphs run outside the image")
        expect(pictures_at + picture_bytes <= len(image), f"{what}: its pictures run outside the image")
        self.picture_bytes = picture_bytes
        self.first_table = min(ranges_at, glyphs_at, pictures_at)
        self.lines = (0, 0, 0, 0)

        # Each bitmap begins where the previous one ends, and the last ends at
        # the end of the face's bitmaps.
        self.glyphs = []
        at = 0
        for index in range(self.glyph_count):
            advance, width, height, left, top, kern_first, kern_second, picture = struct.unpack_from(
                "<HBBbbBBI", image, glyphs_at + glyph_bytes * index)
            left_moved, right_moved = (struct.unpack_from("<bb", image, glyphs_at + glyph_bytes * index + 12)
                                       if self.moves else (0, 0))
            expect(kern_first <= self.kern_firsts and kern_second <= self.kern_seconds,
                   f"{what}, glyph {index}: its kerning class is not one that the face has")
            expect(picture == at, f"{what}, glyph {index}: its picture is at {picture}, not {at}")
            size = (width * height * 2 + 7) // 8
            packed = image[pictures_at + picture:pictures_at + picture + size]
            pixels = [(packed[i // 4] >> (6 - (i % 4) * 2)) & 3 for i in range(width * height)]
            if (width * height) % 4:
                expect(packed[-1] & ((1 << (8 - (width * height % 4) * 2)) - 1) == 0,
                       f"{what}, glyph {index}: the unused bits of its picture's last byte are not zero")
            at += size
            self.glyphs.append({"index": index, "advance": advance, "width": width, "height": height, "left": left,
                                "top": top, "ink": sum(pixels), "pixels": pixels, "packed": packed,
                                "kern_first": kern_first, "kern_second": kern_second, "left_moved": left_moved,
                                "right_moved": right_moved})
        expect(at == picture_bytes, f"{what}: its pictures occupy {at} bytes, and its record states {picture_bytes}")

        # The ranges are in order, with a gap between each two. They number
        # their glyphs consecutively from 1.
        self.by_code: dict[int, dict] = {}
        free = 0
        glyph = 1
        for i in range(range_count):
            first, count, begins = struct.unpack_from("<III", image, ranges_at + 12 * i)
            expect(count > 0 and first >= free, f"{what}: range {i} is empty or out of order")
            expect(i == 0 or first > free, f"{what}: range {i} has no gap after the one before")
            expect(begins == glyph, f"{what}: range {i} begins at glyph {begins}, not {glyph}")
            for code in range(first, first + count):
                self.by_code[code] = self.glyphs[glyph]
                glyph += 1
            free = first + count
        # The glyphs after the last range belong to no character. Each must be
        # the glyph of a ligature.
        self.character_glyphs = glyph
        expect(glyph <= self.glyph_count, f"{what}: its ranges account for {glyph} glyphs of {self.glyph_count}")
        standing = {stands for _, _, _, stands in self.ligatures}
        expect(all(extra in standing for extra in range(glyph, self.glyph_count)),
               f"{what}: it has a glyph that no character maps to and no ligature uses")

    def joined(self, glyphs: list[dict]) -> list[dict]:
        """Returns `glyphs`, which are consecutive, with the face's ligatures in
        place of the glyphs that they join. At each position, the first ligature
        in the face's list that fits applies.
        """
        out = []
        at = 0
        while at < len(glyphs):
            for first, second, third, stands in self.ligatures:
                if glyphs[at]["index"] != first or at + 1 >= len(glyphs) or glyphs[at + 1]["index"] != second:
                    continue
                if third and (at + 2 >= len(glyphs) or glyphs[at + 2]["index"] != third):
                    continue
                out.append(self.glyphs[stands])
                at += 3 if third else 2
                break
            else:
                out.append(glyphs[at])
                at += 1
        return out

    def kern(self, first: dict, second: dict) -> int:
        """Returns how much further after `first` the face places `second`, in
        quarters of a pixel.
        """
        if first["kern_first"] == 0 or second["kern_second"] == 0:
            return 0
        return self.kerning[(first["kern_first"] - 1) * self.kern_seconds + second["kern_second"] - 1]


def check_layout_checksum(image: bytes) -> None:
    """Checks the layout checksum, which covers every byte of the image except
    the bitmaps and the checksum itself.
    """
    expect(image[5] == 1, "bn-font did not set the layout checksum flag")
    faces, _, outlines, lines = struct.unpack_from("<HIHH", image, 6)
    at = 16 + faces * 48 + outlines * 36 + lines * 8
    expected, = struct.unpack_from("<I", image, at)
    layout = bytearray(image)
    for number in reversed(range(faces)):
        pictures, size = struct.unpack_from("<II", image, 16 + number * 48 + 28)
        del layout[pictures:pictures + size]
    del layout[at:at + 4]
    expect(zlib.crc32(layout) == expected, "the layout checksum does not match the font tables")


def read_image(image: bytes) -> list[ImageFace]:
    expect(image[:4] == b"BNFN" and image[4] == 2,
           "the image does not begin with a fonts image's header")
    faces, length, outlines, lines = struct.unpack_from("<HIHH", image, 6)
    expect(length == len(image), f"the image's header states {length} bytes, and the image is {len(image)}")
    expect(outlines == 0, "the image has outline faces, and the preset requests none")
    expect(lines == faces, f"the image has {lines} records of lines for {faces} faces")
    read = [ImageFace(image, number) for number in range(faces)]
    # The records of the faces' lines are between the face records and the first
    # face's tables.
    lines_at = 16 + 48 * faces
    for number, face in enumerate(read):
        face.lines = struct.unpack_from("<hHhH", image, lines_at + 8 * number)
    expect(all(lines_at + 8 * faces + 4 <= face.first_table for face in read),
           "a face's tables begin before the layout checksum ends")
    check_layout_checksum(image)
    return read


# The size of a glyph record in a face whose records store no moves (draw/font.h).
GLYPH_BYTES = 12
LINES = r"underline at (-?\d+), (\d+) thick, strike-out at (-?\d+), (\d+) thick"
BUILD_LINE = re.compile(r"^(\S+) +(\S+) +(\d+) px: +(\d+) glyphs \((\d+) lacking\), pictures +(\d+) bytes; "
                        r"ascent (-?\d+), descent (-?\d+), line (\d+), x-height (\d+); " + LINES +
                        r"; no kerning; no ligatures; stems aligned in (\d+) glyphs$")
INFO_LINE = re.compile(r"^(\S+) +(\S+) +(\d+) px: +(\d+) glyphs; ascent (-?\d+), descent (-?\d+), line (\d+), "
                       r"x-height (\d+); " + LINES + r"; kerning 0 by 0; ligatures 0$")
GLYPH_LINE = re.compile(r"^  U\+([0-9A-F]{4,6}): (?:no glyph|glyph (\d+), advance (\d+), (\d+) by (\d+) at (-?\d+), "
                        r"(-?\d+), ink (\d+), kerning classes 0 and 0, sides moved (-?\d+) and (-?\d+))$")
SIZES_LINE = re.compile(r"^  (.+?) +(\d+) bytes +(\d+)%$")


def deflated(data: bytes) -> int:
    """Returns the length of `data` as a raw DEFLATE stream, compressed at the
    highest level.
    """
    if not data:
        return 0
    compressor = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return len(compressor.compress(data) + compressor.flush())


def runs_of(pixels: list[int]) -> int:
    """Returns the number of runs of one level in `pixels`. A run has at most 64
    pixels.
    """
    runs, level, length = 0, None, 0
    for pixel in pixels:
        if length and (pixel != level or length == 64):
            runs += 1
            length = 0
        level = pixel
        length += 1
    return runs + (1 if length else 0)


def sizes_of(faces: list[ImageFace]) -> dict[str, int]:
    """Returns how many bytes the bitmaps of `faces` need in each encoding that
    `bn-font sizes` names.
    """
    ways = {name: 0 for name in ("uncompressed", "run-length, per glyph", "DEFLATE, per glyph", "smallest, per glyph",
                                 "DEFLATE, groups of 16", "DEFLATE, groups of 64", "DEFLATE, groups of 256",
                                 "DEFLATE, per face")}
    for face in faces:
        for glyph in face.glyphs:
            as_it_is, runs, alone = len(glyph["packed"]), runs_of(glyph["pixels"]), deflated(glyph["packed"])
            ways["uncompressed"] += as_it_is
            ways["run-length, per glyph"] += runs
            ways["DEFLATE, per glyph"] += alone
            ways["smallest, per glyph"] += min(as_it_is, runs, alone)
        for group in (16, 64, 256, len(face.glyphs)):
            name = f"DEFLATE, groups of {group}" if group in (16, 64, 256) else "DEFLATE, per face"
            for first in range(0, len(face.glyphs), group):
                ways[name] += deflated(b"".join(glyph["packed"] for glyph in face.glyphs[first:first + group]))
    return ways


def main() -> int:
    if len(sys.argv) != 5:
        print(__doc__, file=sys.stderr)
        return 2
    tool, fonts, work = sys.argv[1], Path(sys.argv[2]).resolve(), Path(sys.argv[3]).resolve()
    source = Path(sys.argv[4]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    asked = [code for first, last in CHARACTERS for code in range(first, last + 1)]
    written = " ".join(f"U+{first:04X}-U+{last:04X}" for first, last in CHARACTERS)
    try:
        # The preset names one font file relative to its own folder, and the
        # other by its full path.
        preset = work / "presets" / "courier.preset"
        (work / "presets" / "faces").mkdir(parents=True)
        shutil.copy(fonts / FILES[1][2], work / "presets" / "faces" / "The Bold One.ttf")
        preset.write_text("# Courier Prime, as the monospace face.\n"
                          f"sizes {' '.join(str(size) for size in reversed(SIZES))}\n"
                          f"mono bold     faces/The Bold One.ttf   # Found from here.\n"
                          f"mono regular  {fonts / FILES[0][2]}\n"
                          f"characters {written}\n")
        image_path = work / "courier.bnfn"
        result = run(tool, "build", str(preset), "--out", str(image_path))
        expect(result.returncode == 0, f"build exited with {result.returncode} and printed {result.stderr!r}")
        expect(result.stderr == b"", f"build printed a warning: {result.stderr!r}")
        said = result.stdout.decode("utf-8").splitlines()
        image = image_path.read_bytes()
        faces = read_image(image)
        expect(len(faces) == len(FILES) * len(SIZES), f"the image has {len(faces)} faces")
        expect(len(said) == len(faces) + 1, f"build printed {len(said)} lines for {len(faces)} faces")
        expect(said[-1] == f"faces {len(faces)}, pictures {sum(face.picture_bytes for face in faces)} bytes, "
               f"kerning 0 bytes, image {len(image)} bytes", f"build printed an unexpected last line: {said[-1]!r}")
        expect(all(face.kern_firsts == 0 and not face.kerning for face in faces),
               "a face of Courier Prime, which has no kerning, has some in the image")
        expect(all(not face.ligatures and face.character_glyphs == face.glyph_count for face in faces),
               "a face of Courier Prime, which makes no ligatures, has some in the image")
        # The letters of Courier Prime all have the same width. The builder
        # keeps it and does not store moves of the glyphs' sides, so the faces
        # have the shorter glyph records.
        expect(not any(face.moves for face in faces),
               "a face of Courier Prime, a monospace font, stores its glyphs' moves")

        # `bn-font info` reads the image with the firmware's code.
        result = run(tool, "info", str(image_path), "--glyphs", *written.split())
        expect(result.returncode == 0, f"info exited with {result.returncode} and printed {result.stderr!r}")
        info = result.stdout.decode("utf-8").splitlines()
        expect(info[0] == f"image {len(image)} bytes, faces {len(faces)}",
               f"info printed an unexpected first line: {info[0]!r}")
        expect(len(info) == 1 + len(faces) * (1 + len(asked)), f"info printed {len(info)} lines")

        glyphs_checked = 0
        ink: dict[tuple[int, int, int], int] = {}
        number = 0
        for style_name, style, file in FILES:
            font = FontFile(fonts / file)
            for size in SIZES:
                face = faces[number]
                what = f"mono {style_name} at {size}"
                expect((face.role, face.style, face.size) == (2, style, size),
                       f"face {number} is role {face.role}, style {face.style}, size {face.size}: not {what}")
                has = [code for code in asked if font.has(code)]
                expect(sorted(face.by_code) == has,
                       f"{what}: the image has glyphs for {len(face.by_code)} characters, the font for {len(has)}")
                expect(0 < len(has) < len(asked), f"{what}: the font has all or none of the requested characters")

                # The lines that build and info printed for the face.
                line = BUILD_LINE.match(said[number])
                expect(line is not None, f"{what}: build printed an unexpected line: {said[number]!r}")
                expect(line.group(1, 2) == ("mono", style_name) and
                       [int(n) for n in line.groups()[2:-1]] == [size, len(has) + 1, len(asked) - len(has),
                                                                face.picture_bytes, face.ascent, face.descent,
                                                                face.line, face.x_height, *face.lines],
                       f"{what}: build printed {said[number]!r}")
                # Courier Prime is upright, and has stems for the builder to align.
                expect(0 < int(line.groups()[-1]) <= len(has) + 1, f"{what}: build printed {said[number]!r}")
                at = 1 + number * (1 + len(asked))
                line = INFO_LINE.match(info[at])
                expect(line is not None, f"{what}: info printed an unexpected line: {info[at]!r}")
                expect(line.group(1, 2) == ("mono", style_name) and
                       [int(n) for n in line.groups()[2:]] == [size, face.glyph_count, face.ascent, face.descent,
                                                              face.line, face.x_height, *face.lines],
                       f"{what}: info printed {info[at]!r}")

                wanted = (*font.line_at(font.underline, size), *font.line_at(font.strikeout, size))
                expect(face.lines == wanted, f"{what}: its lines are {face.lines}, and the font's are {wanted}")

                # The metrics are plausible for a typeface at this size.
                expect(size / 2 < face.ascent <= size * 3 / 2 and 0 < face.descent < size and face.line >= size,
                       f"{what}: ascent {face.ascent}, descent {face.descent}, line {face.line}")
                expect(face.x_height == face.by_code[ord("x")]["top"], f"{what}: the x-height is not the top of the x")

                for i, code in enumerate(asked):
                    line = GLYPH_LINE.match(info[at + 1 + i])
                    expect(line is not None and int(line.group(1), 16) == code,
                           f"{what}: info printed an unexpected line for U+{code:04X}: {info[at + 1 + i]!r}")
                    glyph = face.by_code.get(code)
                    if glyph is None:
                        expect(line.group(2) is None,
                               f"{what}: info reports a glyph for U+{code:04X}, and the image has none")
                        continue
                    expect(line.group(2) is not None and
                           [int(n) for n in line.groups()[1:]] == [glyph["index"], glyph["advance"], glyph["width"],
                                                                  glyph["height"], glyph["left"], glyph["top"],
                                                                  glyph["ink"], glyph["left_moved"],
                                                                  glyph["right_moved"]],
                           f"{what}: info printed {info[at + 1 + i]!r} for U+{code:04X}, and the image has {glyph}")
                    # The font's width for the character at this size, in
                    # quarters of a pixel, rounded to the nearest.
                    wanted = (font.width(code) * size * 4 * 2 + font.units_per_em) // (2 * font.units_per_em)
                    expect(glyph["advance"] == wanted,
                           f"{what}: U+{code:04X} moves the pen {glyph['advance']} quarters, and the font's width "
                           f"of {font.width(code)} in {font.units_per_em} is {wanted}")
                    glyphs_checked += 1

                # A space has no ink. A letter has some ink, but does not fill
                # its bitmap.
                expect(face.by_code[0x20]["width"] == 0 and face.by_code[0x20]["ink"] == 0, f"{what}: a space has ink")
                for letter in "AMgx@":
                    glyph = face.by_code[ord(letter)]
                    expect(0 < glyph["ink"] < 3 * glyph["width"] * glyph["height"],
                           f"{what}: {letter} has no ink or is all ink")
                    expect(glyph["width"] <= size and glyph["height"] <= size * 3 // 2,
                           f"{what}: {letter} is {glyph['width']} by {glyph['height']}")
                expect(face.by_code[ord("g")]["height"] > face.by_code[ord("g")]["top"],
                       f"{what}: a g does not descend below the baseline")
                expect(face.by_code[ord(".")]["ink"] < face.by_code[ord("x")]["ink"] < face.by_code[ord("M")]["ink"],
                       f"{what}: a full stop, an x and an M are not in the order of their ink")
                ink[(style, size, 0)] = sum(glyph["ink"] for glyph in face.glyphs)
                number += 1
        for size in SIZES:
            expect(ink[(1, size, 0)] > ink[(0, size, 0)], f"at {size}, the bold has no more ink than the regular")
        expect(ink[(0, SIZES[0], 0)] < ink[(0, SIZES[1], 0)] < ink[(0, SIZES[2], 0)],
               "a larger size has no more ink than a smaller")

        # The sizes of the bitmaps in other encodings, for each size of face and
        # for all faces together.
        result = run(tool, "sizes", str(image_path))
        expect(result.returncode == 0, f"sizes exited with {result.returncode} and printed {result.stderr!r}")
        sized = result.stdout.decode("utf-8").splitlines()
        pictures = sum(face.picture_bytes for face in faces)
        expect(sized[0] == f"image {len(image)} bytes: tables {len(image) - pictures}, pictures {pictures}",
               f"sizes printed an unexpected first line: {sized[0]!r}")
        at = 1
        for heading, those in [*((f"{size} px", [face for face in faces if face.size == size]) for size in SIZES),
                               ("all", faces)]:
            expect(sized[at] == f"{heading}: {len(those)} faces, {sum(face.glyph_count for face in those)} glyphs",
                   f"sizes printed an unexpected line for {heading}: {sized[at]!r}")
            wanted = sizes_of(those)
            for line, (name, here) in zip(sized[at + 1:at + 9], wanted.items()):
                said_of = SIZES_LINE.match(line)
                expect(said_of is not None and said_of.group(1) == name, f"sizes, {heading}: {line!r} is not {name}")
                there, share = int(said_of.group(2)), int(said_of.group(3))
                if "DEFLATE" in name or "smallest" in name:
                    expect(abs(there - here) * 50 <= here,
                           f"sizes, {heading}, {name}: bn-font reports {there} bytes, and this test computes {here}")
                else:
                    expect(there == here,
                           f"sizes, {heading}, {name}: bn-font reports {there} bytes, and this test computes {here}")
                expect(abs(share - 100 * there / wanted["uncompressed"]) <= 0.5,
                       f"sizes, {heading}: wrong share in {line!r}")
            at += 9
        counted = re.match(r"^smallest, per glyph: (\d+) uncompressed, (\d+) run-length, (\d+) DEFLATE$", sized[at])
        expect(counted is not None and sum(int(n) for n in counted.groups()) == sum(face.glyph_count for face in faces),
               f"sizes printed an unexpected last line: {sized[at]!r}")
        expect(len(sized) == at + 1, f"sizes printed {len(sized)} lines")
        # The grays in the bitmaps compress, and compress better in larger
        # groups.
        whole = sizes_of(faces)
        expect(whole["DEFLATE, per face"] < whole["DEFLATE, groups of 16"] < whole["smallest, per glyph"] <
               whole["uncompressed"], f"the encodings' sizes are not in the expected order: {whole}")
        for name, path in (("an image cut short", work / "cut.bnfn"),):
            path.write_bytes(image[:-1])
            result = run(tool, "sizes", str(path))
            expect(result.returncode == 1 and result.stderr.decode("utf-8").strip().endswith(": bad image"),
                   f"{name}: sizes exited with {result.returncode} and printed {result.stderr!r}")
        expect(run(tool, "sizes").returncode == 1, "sizes with no image does not exit with 1")

        # The preset in two files, with its fonts in the folder that --fonts
        # names, must build the same image.
        (work / "parts").mkdir()
        shutil.copy(fonts / FILES[1][2], fonts_copy := work / "parts" / FILES[1][2])
        shutil.copy(fonts / FILES[0][2], work / "parts" / FILES[0][2])
        (work / "ladder.preset").write_text(f"sizes {' '.join(str(size) for size in SIZES)}\n")
        (work / "faces.preset").write_text(f"mono regular {FILES[0][2]}\nmono bold {FILES[1][2]}\n"
                                          f"characters {written}\n")
        in_parts = work / "in-parts.bnfn"
        result = run(tool, "build", str(work / "ladder.preset"), str(work / "faces.preset"), "--fonts",
                     str(fonts_copy.parent), "--out", str(in_parts))
        expect(result.returncode == 0, f"build in parts exited with {result.returncode} and printed {result.stderr!r}")
        expect(in_parts.read_bytes() == image, "the preset in two files builds a different image")
        # Without --fonts, bn-font looks for the fonts beside the presets, and
        # does not find them there. An error in one of the files must name that
        # file.
        result = run(tool, "build", str(work / "ladder.preset"), str(work / "faces.preset"), "--out", str(in_parts))
        expect(result.returncode == 1 and "FreeType cannot read it as a font" in result.stderr.decode("utf-8"),
               f"build in parts without --fonts exited with {result.returncode} and printed {result.stderr!r}")
        (work / "wrong.preset").write_text("mono regular a.ttf\nmono light b.ttf\n")
        result = run(tool, "build", str(work / "ladder.preset"), str(work / "wrong.preset"), "--out", str(in_parts))
        expect(result.returncode == 1 and "wrong.preset: line 2: a style is " in result.stderr.decode("utf-8"),
               f"build with a wrong part exited with {result.returncode} and printed {result.stderr!r}")

        # The build must pin every font file that the repository's presets and
        # the built-in pack's script fonts name, and no other file.
        pinned = set()
        listing = (source / "third_party" / "fonts" / "CMakeLists.txt").read_text()
        for family, url, digest in re.findall(r'bn_font_file\(([\w-]+) "([^"]+)"\s+([0-9a-f]{64})\)', listing):
            pinned.add(f"{family}/{url.rsplit('/', 1)[1]}")
        named = set()
        presets = sorted((source / "tools" / "font" / "presets").glob("*.preset"))
        for path in presets:
            for line in path.read_text().splitlines():
                words = line.split("#")[0].split()
                if len(words) >= 3 and words[0] in ("serif", "sans", "mono", "fallback", "ui"):
                    named.add(" ".join(words[2:]))
        expect(len(presets) == 12 and len(named) >= 34,
               f"the repository has {len(presets)} presets naming {len(named)} font files")
        scripts = re.findall(r'\{0x[0-9a-f]+, 0x[0-9a-f]+, \d+, "(\w+)"\}',
                             (source / "fonts" / "include" / "fonts" / "script_faces.h").read_text())
        expect(len(scripts) == 15, f"the built-in pack has {len(scripts)} script fonts")
        named.update(f"noto/{name}-Regular.ttf" for name in scripts)
        expect(named == pinned, f"named and not pinned: {sorted(named - pinned)}; pinned and not named: "
                                f"{sorted(pinned - named)}")
        expect(len(re.findall(r"bn_font_file\(", listing)) == len(pinned), "a font file is pinned twice")

        again = work / "again.bnfn"
        expect(run(tool, "build", str(preset), "--out", str(again)).returncode == 0, "build fails the second time")
        expect(again.read_bytes() == image, "the same preset builds a different image the second time")

        # If a reading face lacks some of its styles, bn-font warns and builds
        # it.
        (work / "serif.preset").write_text(f"sizes 20\ncharacters U+0041\nserif regular {fonts / FILES[0][2]}\n")
        result = run(tool, "build", str(work / "serif.preset"), "--out", str(work / "serif.bnfn"))
        warnings = result.stderr.decode("utf-8").splitlines()
        expect(result.returncode == 0 and len(warnings) == 3 and
               all(line.startswith("bn-font: warning: serif ") for line in warnings),
               f"a serif with one style: build exited with {result.returncode} and printed {result.stderr!r}")
        expect(len(read_image((work / "serif.bnfn").read_bytes())) == 1,
               "a serif with one style: the image does not have one face")

        refused = {
            "no-sizes": (f"mono regular {fonts / FILES[0][2]}\n", "no sizes are given"),
            "a-size-too-large": (f"sizes 20 200\nmono regular {fonts / FILES[0][2]}\n", "line 1: a size"),
            "a-role-there-is-not": ("sizes 20\nscript regular a.ttf\n", "line 2: a line begins with"),
            "a-face-twice": ("sizes 20\nmono bold a.ttf\nmono bold b.ttf\n", "line 3: mono bold was named already"),
            "no-such-font": ("sizes 20\nmono regular no-such-font.ttf\n", "FreeType cannot read it as a font"),
            "not-a-font": ("sizes 20\nmono regular not-a-font.preset\n", "FreeType cannot read it as a font"),
        }
        for name, (text, error) in refused.items():
            (work / f"{name}.preset").write_text(text)
            out = work / f"{name}.bnfn"
            result = run(tool, "build", str(work / f"{name}.preset"), "--out", str(out))
            expect(result.returncode == 1 and error in result.stderr.decode("utf-8"),
                   f"{name}: build exited with {result.returncode} and printed {result.stderr!r}")
            expect(not out.exists(), f"{name}: build wrote an image anyway")
        short = work / "short.bnfn"
        short.write_bytes(image[:-1])
        for name, path in (("an image cut short", short), ("a preset as an image", preset)):
            result = run(tool, "info", str(path))
            expect(result.returncode == 1 and result.stderr.decode("utf-8").strip().endswith(": bad image"),
                   f"{name}: info exited with {result.returncode} and printed {result.stderr!r}")

        expect(run(tool).returncode == 1, "bn-font with no command does not exit with 1")
        expect(run(tool, "build", str(preset)).returncode == 1, "build with no output path does not exit with 1")
        expect(run(tool, "build", str(work / "no-such.preset"), "--out", str(work / "x.bnfn")).returncode == 1,
               "build of a missing preset does not exit with 1")
        expect(run(tool, "info", str(work / "no-such.bnfn")).returncode == 1,
               "info of a missing image does not exit with 1")
        expect(run(tool, "info", str(image_path), "--glyphs").returncode == 1,
               "info --glyphs with no characters does not exit with 1")
        expect(run(tool, "info", str(image_path), "--glyphs", "0041").returncode == 1,
               "info --glyphs 0041 does not exit with 1")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"{len(faces)} faces of Courier Prime at {len(SIZES)} sizes, {glyphs_checked} glyphs: the image's characters "
          f"and advances match the font's, and bn-font reads back what the image's bytes hold")
    return 0


if __name__ == "__main__":
    sys.exit(main())
