"""The seeds of the fuzz target font (tests/fuzz/font_fuzz.cpp).

Its input: byte 0 (whether the target corrects the image's length, and how much
room the map has), four code points to request, then a fonts image.
"""

from __future__ import annotations

import struct
import zlib

from .builders import outline_bytes
from .registry import write


def font_image(faces: list[dict]) -> bytes:
    """Returns a fonts image (draw/font.h) in its simplest form. Each face has a
    role, a style, a size, and these:

    `glyphs`: a map from each code point to (advance, width, height, left, top).
      The function draws each glyph as a block of ink.
    `kerning`, if any: a map from two code points to the distance, in quarters
      of a pixel, that the second moves further on after the first. Each
      character that is the first of a pair has its own class among the first
      classes, in the order of the code points, and each that is the second has
      its own class among the second classes.
    `ligatures`, if any, in the order in which the code tries them: the two or
      three code points that form each ligature, and the code point whose glyph
      represents it, or -1, -2, and so on for a glyph of `extras`.
    `extras`, if any: glyphs without a character, which follow the others.

    In every other face, from the first, a glyph's record is 14 bytes long and
    states by how much its sides were moved, as `bn-font` moves them to line up
    its stems. The amounts are small and differ from glyph to glyph. In the
    other faces, a record is 12 bytes long and has no such amounts."""
    out = bytearray(16 + 48 * len(faces))
    out[0:5] = b"BNFN\x02"
    struct.pack_into("<H", out, 6, len(faces))
    for number, face in enumerate(faces):
        drawn = ([(40, 6, 9, 0, 9)] + [face["glyphs"][code] for code in sorted(face["glyphs"])] +
                 list(face.get("extras", [])))
        ranges: list[list[int]] = []
        for glyph, code in enumerate(sorted(face["glyphs"]), start=1):
            if ranges and ranges[-1][0] + ranges[-1][1] == code:
                ranges[-1][1] += 1
            else:
                ranges.append([code, 1, glyph])
        ranges_at = len(out)
        for first, count, glyph in ranges:
            out += struct.pack("<III", first, count, glyph)
        kerning = face.get("kerning", {})
        firsts = {code: at for at, code in enumerate(sorted({first for first, _ in kerning}), start=1)}
        seconds = {code: at for at, code in enumerate(sorted({second for _, second in kerning}), start=1)}
        codes = [None] + sorted(face["glyphs"]) + [None] * len(face.get("extras", []))
        glyphs_at = len(out)
        pictures = bytearray()
        moves = number % 2 == 0
        for index, (advance, width, height, left, top) in enumerate(drawn):
            out += struct.pack("<HBBbbBBI", advance, width, height, left, top, firsts.get(codes[index], 0),
                               seconds.get(codes[index], 0), len(pictures))
            if moves:
                out += struct.pack("<bb", (index * 7) % 61 - 30, (index * 11) % 61 - 30)
            pixels = [(x + y + index) % 4 for y in range(height) for x in range(width)]
            packed = bytearray((len(pixels) * 2 + 7) // 8)
            for at, ink in enumerate(pixels):
                packed[at // 4] |= ink << (6 - (at % 4) * 2)
            pictures += packed
        kerning_at = len(out)
        table = bytearray(len(firsts) * len(seconds))
        for (first, second), quarters in kerning.items():
            table[(firsts[first] - 1) * len(seconds) + seconds[second] - 1] = quarters & 0xFF
        out += table
        ligatures_at = len(out)
        ligatures = face.get("ligatures", [])
        for made_of, stands in ligatures:
            numbers = [codes.index(code) for code in made_of] + [0]
            out += struct.pack("<HHHH", numbers[0], numbers[1], numbers[2],
                               codes.index(stands) if stands >= 0 else len(face["glyphs"]) - stands)
        pictures_at = len(out)
        out += pictures
        struct.pack_into("<BBHhhHHIIIIII", out, 16 + 48 * number, face["role"], face["style"], face["size"],
                         face["size"] - 4, 5, face["size"] + 4, face["size"] // 2, len(ranges), ranges_at,
                         len(drawn), glyphs_at, pictures_at, len(pictures))
        if table:
            struct.pack_into("<IBB", out, 16 + 48 * number + 36, kerning_at, len(firsts), len(seconds))
        if ligatures:
            struct.pack_into("<BBI", out, 16 + 48 * number + 42, len(ligatures), 0, ligatures_at)
        out[16 + 48 * number + 43] = 1 if moves else 0
    struct.pack_into("<I", out, 8, len(out))
    return bytes(out)


def make() -> None:

    def seed(name: str, image: bytes, mended: bool = False, asked: tuple[int, ...] = (0x61, 0x20, 0xE9, 0x2010),
             choices: int = 0) -> None:
        write("font", name, bytes([int(mended) | choices]) + struct.pack("<4H", *asked) + image)

    letters = {code: (36 + code % 5, 7, 9, 0, 9) for code in range(0x61, 0x67)}
    letters[0x20] = (20, 0, 0, 0, 0)
    letters[0xE9] = (38, 7, 12, -1, 12)
    one = [{"role": 0, "style": 0, "size": 20, "glyphs": letters}]
    seed("one-face", font_image(one))
    seed("ui-face", font_image([{"role": 4, "style": 0, "size": 22, "glyphs": letters}]))
    seed("four-styles-and-a-fallback", font_image(
        [{"role": 0, "style": style, "size": 20, "glyphs": letters} for style in range(4)]
        + [{"role": 3, "style": 0, "size": 20, "glyphs": {0x3B1: (40, 8, 9, 0, 9), 0x2010: (24, 5, 2, 1, 5)}}]))
    seed("two-sizes", font_image([{"role": 1, "style": 1, "size": size, "glyphs": letters} for size in (16, 30)]))
    apart = {code: (30 + code % 7, 3, 4, 0, 4) for code in range(0x100, 0x1C0, 3)}
    seed("many-ranges", font_image([{"role": 2, "style": 0, "size": 12, "glyphs": apart}]), asked=(0x100, 0x101, 0x1BD, 0xFF))
    seed("no-glyphs-but-the-first", font_image([{"role": 0, "style": 0, "size": 20, "glyphs": {}}]))
    seed("no-faces", font_image([]))
    head = bytearray(font_image([]))
    head[5] = 1
    struct.pack_into("<I", head, 8, 20)
    seed("with-layout-checksum", bytes(head) + struct.pack("<I", zlib.crc32(head)))
    seed("short-layout-checksum", bytes(head) + bytes(3), mended=True)

    whole = font_image(one)
    seed("with-more-after-it", whole + bytes(range(64)))
    seed("cut-short", whole[:-9])
    seed("cut-short-and-mended", whole[:-9], mended=True)
    seed("cut-in-its-faces", whole[:40], mended=True)
    # A glyph whose bitmap begins too late to fit, and one whose bitmap is too
    # large to fit.
    spoiled = bytearray(whole)
    glyphs_at = struct.unpack_from("<I", whole, 16 + 24)[0]
    struct.pack_into("<I", spoiled, glyphs_at + 12 * 3 + 8, 0xFFFFFFF0)
    spoiled[glyphs_at + 12 * 4 + 2] = 255
    spoiled[glyphs_at + 12 * 4 + 3] = 255
    seed("pictures-outside-their-face", bytes(spoiled))
    # A range that points past the glyphs, and ranges out of order.
    spoiled = bytearray(whole)
    ranges_at = struct.unpack_from("<I", whole, 16 + 16)[0]
    struct.pack_into("<I", spoiled, ranges_at + 12 + 8, 0xFFFFFFFE)
    seed("a-range-past-the-glyphs", bytes(spoiled))
    spoiled = bytearray(whole)
    spoiled[ranges_at:ranges_at + 12], spoiled[ranges_at + 12:ranges_at + 24] = (
        whole[ranges_at + 12:ranges_at + 24], whole[ranges_at:ranges_at + 12])
    seed("ranges-out-of-order", bytes(spoiled))
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 12, 0x7FFFFFFF)
    seed("more-ranges-than-fit", bytes(spoiled))
    spoiled = bytearray(whole)
    struct.pack_into("<H", spoiled, 6, 1025)
    seed("more-faces-than-may-be", bytes(spoiled))

    # Kerning: a face that kerns, queried for letters that it kerns. Then two
    # faces that kern the same letters differently, and one beside them that
    # does not kern. There are four classes of first glyphs and five of second
    # glyphs, so that a row's length differs from the number of rows.
    pairs = {(0x61, 0x62): -4, (0x61, 0x63): 2, (0x64, 0x62): -8, (0x66, 0x66): 5, (0xE9, 0x61): -1,
             (0x64, 0x65): 7}
    kerned = [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs}]
    seed("kerned", font_image(kerned), asked=(0x61, 0x62, 0x64, 0x63))
    seed("kerned-through-a-small-map", font_image(kerned), asked=(0x61, 0x62, 0x64, 0xE9), choices=0x02 | (5 << 2))
    seed("faces-that-kern-and-one-that-does-not", font_image(
        [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs},
         {"role": 0, "style": 2, "size": 20, "glyphs": letters, "kerning": {(0x61, 0x62): 9, (0x62, 0x61): -9}},
         {"role": 2, "style": 0, "size": 20, "glyphs": letters}]), asked=(0x61, 0x62, 0x64, 0x63))
    whole = font_image(kerned)
    glyphs_at = struct.unpack_from("<I", whole, 16 + 24)[0]
    # A glyph whose class has no row in the table, and one whose class has no
    # column.
    spoiled = bytearray(whole)
    spoiled[glyphs_at + 12 * 2 + 6] = 200
    spoiled[glyphs_at + 12 * 3 + 7] = 255
    seed("classes-the-table-has-not", bytes(spoiled), asked=(0x61, 0x62, 0x64, 0x63))
    # The same, with the class that is one past the last of each kind.
    firsts, seconds = struct.unpack_from("<BB", whole, 16 + 40)
    spoiled = bytearray(whole)
    spoiled[glyphs_at + 12 * 2 + 6] = firsts + 1
    spoiled[glyphs_at + 12 * 3 + 7] = seconds + 1
    seed("a-class-past-the-last", bytes(spoiled), asked=(0x61, 0x62, 0x64, 0x63))
    # A table that begins too near the end to fit, and one with more classes
    # than fit.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 36, len(whole) - 3)
    seed("kerning-outside-the-image", bytes(spoiled))
    # A table whose first row is inside the image and whose last is not.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 36, len(whole) - seconds - 2)
    seed("kerning-that-runs-off-the-end", bytes(spoiled), asked=(0x61, 0x62, 0x64, 0x63))
    spoiled = bytearray(whole)
    spoiled[16 + 40] = 255
    spoiled[16 + 41] = 255
    seed("more-classes-than-fit", bytes(spoiled))
    # A table after everything else of its face, at the end of the image.
    spoiled = bytearray(whole)
    kerning_at, firsts, seconds = struct.unpack_from("<IBB", whole, 16 + 36)
    struct.pack_into("<I", spoiled, 16 + 36, len(whole))
    spoiled += bytes(range(1, firsts * seconds + 1))
    seed("kerning-apart-from-its-face", bytes(spoiled), mended=True, asked=(0x61, 0x62, 0x64, 0x63))
    # A table before everything else of its face: the second of two faces has
    # the first face's table.
    two = bytearray(font_image(kerned + [{"role": 1, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs}]))
    two[16 + 48 + 36:16 + 48 + 40] = two[16 + 36:16 + 40]
    seed("kerning-before-its-face", bytes(two), asked=(0x61, 0x62, 0x64, 0x63))
    # Ligatures: a face that has ligatures, queried for letters that form them.
    # A ligature of three letters comes before the one of its first two, as in a
    # font. Some ligatures use a character's glyph, and others use a glyph
    # without a character. The last has the same letters as an earlier one, so
    # the code never reaches it.
    joins = [((0x61, 0x62, 0x63), -1), ((0x61, 0x62), -2), ((0x64, 0x64), 0xE9), ((0x63, 0x61, 0x64), -1),
             ((0x61, 0x62), 0x66)]
    extras = [(70, 12, 9, 0, 9), (55, 9, 9, 0, 9)]
    joined = [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs, "ligatures": joins,
               "extras": extras}]
    seed("ligatures", font_image(joined), asked=(0x61, 0x62, 0x63, 0x64))
    seed("ligatures-through-a-small-map", font_image(joined), asked=(0x61, 0x62, 0x63, 0x64), choices=0x02 | (5 << 2))
    seed("faces-that-join-and-one-that-does-not", font_image(
        [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "ligatures": joins, "extras": extras},
         {"role": 0, "style": 2, "size": 20, "glyphs": letters, "ligatures": [((0x62, 0x61), 0x63)]},
         {"role": 2, "style": 0, "size": 20, "glyphs": letters}]), asked=(0x61, 0x62, 0x63, 0x64))
    # A ligature of two letters before a ligature of three that begins with the
    # same two. The code therefore never forms the longer one.
    seed("a-ligature-of-two-before-one-of-three", font_image(
        [{"role": 0, "style": 0, "size": 20, "glyphs": letters,
          "ligatures": [((0x61, 0x62), 0x65), ((0x61, 0x62, 0x63), 0x66)]}]), asked=(0x61, 0x62, 0x63, 0x64))
    whole = font_image(joined)
    count, _, ligatures_at = struct.unpack_from("<BBI", whole, 16 + 42)
    glyph_count = struct.unpack_from("<I", whole, 16 + 20)[0]
    # Ligatures whose glyph the face does not have: the glyph after its last
    # one, and the largest glyph number. The first is the ligature of three, so
    # the code does not reach the ligature of two after it either.
    spoiled = bytearray(whole)
    struct.pack_into("<H", spoiled, ligatures_at + 6, glyph_count)
    struct.pack_into("<H", spoiled, ligatures_at + 8 * 2 + 6, 0xFFFF)
    seed("ligatures-of-glyphs-the-face-has-not", bytes(spoiled), asked=(0x61, 0x62, 0x63, 0x64))
    # A ligature that is made of a glyph that the face does not have, and one
    # that is made of glyph 0, which represents any character that the face
    # lacks.
    spoiled = bytearray(whole)
    struct.pack_into("<H", spoiled, ligatures_at + 2, glyph_count + 7)
    struct.pack_into("<H", spoiled, ligatures_at + 8, 0)
    seed("ligatures-made-of-glyphs-the-face-has-not", bytes(spoiled), asked=(0x61, 0x62, 0x63, 0x7A))
    # A list that begins too near the end to fit, one whose last ligature runs
    # past the end, and one with more ligatures than fit.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 44, len(whole) - 3)
    seed("ligatures-outside-the-image", bytes(spoiled))
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 44, len(whole) - 8 * count + 1)
    seed("ligatures-that-run-off-the-end", bytes(spoiled), asked=(0x61, 0x62, 0x63, 0x64))
    spoiled = bytearray(whole)
    spoiled[16 + 42] = 255
    seed("more-ligatures-than-fit", bytes(spoiled))
    # A list after everything else of its face, at the end of the image.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 44, len(whole))
    spoiled += whole[ligatures_at:ligatures_at + 8 * count]
    seed("ligatures-apart-from-its-face", bytes(spoiled), mended=True, asked=(0x61, 0x62, 0x63, 0x64))
    # A list before everything else of its face: the second of two faces has the
    # first face's list.
    two = bytearray(font_image(joined + [{"role": 1, "style": 0, "size": 20, "glyphs": letters, "ligatures": joins,
                                          "extras": extras}]))
    two[16 + 48 + 44:16 + 48 + 48] = two[16 + 44:16 + 48]
    seed("ligatures-before-its-face", bytes(two), asked=(0x61, 0x62, 0x63, 0x64))
    whole = font_image(one)
    seed("another-version", whole[:4] + b"\x03" + whole[5:])
    seed("the-version-before", whole[:4] + b"\x01" + whole[5:])
    seed("not-an-image", b"<svg/>" * 20)
    seed("nothing", b"")

    # Faces of outlines: their records follow the records of the other faces,
    # and their tables and outlines are at the end of the image.
    def with_outlines(image: bytes, faces: list[dict]) -> bytes:
        count = struct.unpack_from("<H", image, 6)[0]
        records = 16 + count * 48
        moved = len(faces) * 36
        out = bytearray(image[:records] + bytes(moved) + image[records:])
        for face in range(count):
            for field in (16, 24, 28, 36, 44):
                at = 16 + face * 48 + field
                struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + moved)
        struct.pack_into("<H", out, 12, len(faces))
        for number, face in enumerate(faces):
            codes = sorted(face["glyphs"])
            ranges_at = len(out)
            ranges = []
            for index, code in enumerate(codes):
                if ranges and ranges[-1][0] + ranges[-1][1] == code:
                    ranges[-1][1] += 1
                else:
                    ranges.append([code, 1, index])
            for first, length, glyph in ranges:
                out += struct.pack("<III", first, length, glyph)
            glyphs_at = len(out)
            outlines = b""
            for code in codes:
                advance, outline = face["glyphs"][code]
                out += struct.pack("<HHI", advance, len(outline), len(outlines))
                outlines += outline
            outlines_at = len(out)
            out += outlines
            struct.pack_into("<BBHhhHHIIIIII", out, records + number * 36, face["role"], face["style"],
                             face.get("units", 1000), 800, 200, 700, 500, len(ranges), ranges_at, len(codes), glyphs_at,
                             outlines_at, len(outlines))
        struct.pack_into("<I", out, 8, len(out))
        return bytes(out)

    box = outline_bytes([[(0, 0, 0), (0, 700, 0), (500, 700, 0), (500, 0, 0)]])
    curved = outline_bytes([[(60, 0, 0), (60, 714, 0), (330, 714, 1), (560, 530, 0), (560, 400, 2), (440, 370, 2),
                             (350, 0, 0)]])
    capitals = {0x20: (250, b""), 0x61: (600, box), 0x62: (610, curved), 0xE9: (620, box + curved[:5])}
    outlined = with_outlines(whole, [{"role": 0, "style": 0, "glyphs": capitals},
                                     {"role": 1, "style": 3, "units": 2048, "glyphs": {0x2010: (300, box)}}])
    seed("with-outlines", outlined)
    seed("with-outlines-and-room-for-half", outlined, choices=2 | (3 << 2))
    seed("with-outlines-and-no-faces", with_outlines(font_image([]), [{"role": 2, "style": 1, "glyphs": capitals}]))
    seed("with-outlines-cut-short", outlined[:-20], mended=True)
    seed("with-more-outlines-than-there-are", outlined[:12] + b"\x05\x00" + outlined[14:])
    spoiled = bytearray(outlined)
    record = 16 + 48
    struct.pack_into("<H", spoiled, record + 2, 0)
    seed("with-outlines-of-no-units", bytes(spoiled))
    spoiled = bytearray(outlined)
    glyphs_at = struct.unpack_from("<I", outlined, record + 24)[0]
    struct.pack_into("<I", spoiled, glyphs_at + 8 + 4, 0xFFFFFF00)
    struct.pack_into("<H", spoiled, glyphs_at + 16 + 2, 0xFFFF)
    seed("with-an-outline-outside-its-face", bytes(spoiled))

    # Records of the faces' underlines and strike-through lines, after the
    # records of the faces and of the faces of outlines. The header counts these
    # records, and everything after them moves.
    def with_lines(image: bytes, lines: list[tuple[int, int, int, int]]) -> bytes:
        count, outlines = struct.unpack_from("<H", image, 6)[0], struct.unpack_from("<H", image, 12)[0]
        records = 16 + count * 48 + outlines * 36
        moved = len(lines) * 8
        out = bytearray(image[:records] + b"".join(struct.pack("<hHhH", *line) for line in lines) + image[records:])
        for face in range(count):
            for field in (16, 24, 28, 36, 44):
                at = 16 + face * 48 + field
                struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + moved)
        for face in range(outlines):
            for field in (16, 24, 28):
                at = 16 + count * 48 + face * 36 + field
                struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + moved)
        struct.pack_into("<H", out, 14, len(lines))
        struct.pack_into("<I", out, 8, len(out))
        return bytes(out)

    two_sizes = font_image([{"role": 1, "style": 1, "size": size, "glyphs": letters} for size in (16, 30)])
    lined = with_lines(two_sizes, [(-3, 2, 8, 2), (-40, 0, 300, 0)])
    seed("with-lines", lined)
    seed("with-lines-through-a-small-map", lined, choices=2 | (1 << 2))
    seed("with-lines-and-outlines", with_lines(outlined, [(-2, 1, 9, 2)]))
    seed("with-lines-for-fewer-faces", with_lines(two_sizes, [(-3, 2, 8, 2)]))
    seed("with-lines-cut-short", lined[:16 + 2 * 48 + 4], mended=True)

    # The layout checksum and the family table, after the records of lines.
    # Everything after them moves. `numbers` has the family number of each face
    # and then of each face of outlines, and `names` has the role and the name
    # of each family.
    def with_families(image: bytes, numbers: list[int], names: list[tuple[int, bytes]]) -> bytes:
        count, outlines, lines = (struct.unpack_from("<H", image, at)[0] for at in (6, 12, 14))
        records = 16 + count * 48 + outlines * 36 + lines * 8
        table = struct.pack("<I", 0x5EEDF00D) + bytes(numbers)
        table += b"".join(struct.pack("<BB46s", role, len(name), name) for role, name in names)
        out = bytearray(image[:records] + table + image[records:])
        fields = [16 + face * 48 + field for face in range(count) for field in (16, 24, 28, 36, 44)]
        fields += [16 + count * 48 + face * 36 + field for face in range(outlines) for field in (16, 24, 28)]
        for at in fields:
            struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + len(table))
        out[5] = 3 | len(names) << 2
        struct.pack_into("<I", out, 8, len(out))
        return bytes(out)

    voices = font_image([{"role": role, "style": 0, "size": 20, "glyphs": letters} for role in (0, 0, 1)])
    voices = with_outlines(voices, [{"role": 0, "style": 0, "glyphs": capitals}])
    voices = with_lines(voices, [(-3, 2, 8, 2)] * 3)
    names = [(0, b"One Serif"), (1, b"Sans"), (0, b"Autre s\xc3\xa9rif")]
    seed("with-named-families", with_families(voices, [0, 1, 0, 1], names))
