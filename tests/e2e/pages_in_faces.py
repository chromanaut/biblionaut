#!/usr/bin/env python3
"""End-to-end test of `bn-pages --fonts`, which lays out chapters in the faces
of a fonts image.

The test generates chapters, and makes an image with `bn-font` from fonts that
the build downloads for its tests. The tool computes the measures of each block
and chooses the face of each run with the firmware's code
(layout/face_setting.h), and measures the text in the faces
(layout/face_measure.h). This script computes the same figures a second time,
with none of that code. It adds up the advances that `bn-font info` prints, and
chooses the pages by adding up the heights of the lines, as pages_tool.py does
for the made-up face.

The three fonts have different widths, so a line's width shows which faces the
line is in. The image has no bold, no italic for the sans, and no monospace
face, so the tool must use the nearest style, and the role that the reader
chose, in their place.

The test also covers:

  - the class of the book's body text (serif or sans), which is unknown while
    a book with a chapter that has not been imported has too little text
    (`--body-after`);
  - the hyphens that the table TABLE adds, in the languages that it is for and
    in no others;
  - a page that `--image` draws for each simulated device, which the script
    reads back from the PNG with zlib;
  - the file of a glyph store (`bn-pages glyphs --store`, draw/glyph_store.h),
    which the script reads with a second reader, reference/glyph_store.py.

usage: pages_in_faces.py BN_PAGES BN_BUNDLE BN_FONT NOTO_DIR COURIER_DIR TABLE WORK_DIR
"""

from __future__ import annotations

import math
import random
import re
import shutil
import sys
import zlib
from fractions import Fraction
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
import pages_tool  # noqa: E402
import segment_tool  # noqa: E402
from reference import glyph_store  # noqa: E402
from reference.segment import to_text  # noqa: E402
from support import Failure, expect, run  # noqa: E402

SIZES = (20, 26, 34)
LETTERS = "abdehimnou"
MARKS = ".,"
SMALL_CAPITALS = 16  # The style bit of text in small capitals.
# The letters of the runs in small capitals. No face has small capitals, so the
# tool draws these letters as capitals, which no face kerns.
CAPITAL_LETTERS = "ehim"
PAGE = (1600, 600)  # The width of a page's text in quarters of a pixel, and its height in pixels.
MOST_FACES = 8
UNSET, SERIF, SANS, MONO, SCRIPT, OTHER = range(6)
HEADING, PICTURE_BLOCK = 2, 4
FACE = re.compile(r"^(serif|sans|mono|fallback) +(regular|italic|bold|bold-italic) +(\d+) px: .* line (\d+),")
GLYPH = re.compile(r"^  U\+([0-9A-F]+): glyph \d+, advance (\d+),.* sides moved (-?\d+) and (-?\d+)$")


# ---- The image ----

def make_image(bn_font: str, noto: Path, courier: Path, work: Path) -> tuple[Path, dict, str]:
    """Returns the image; its faces by role, style, and size; and the letters
    that the text uses. Each face has the distance between its baselines, the
    advance of each character in quarters of a pixel, and how far `bn-font`
    moved each character's sides, in 64ths."""
    preset = work / "faces.preset"
    preset.write_text(f"sizes {' '.join(str(size) for size in SIZES)}\n"
                      f"serif regular {noto / 'NotoSans-Regular.ttf'}\n"
                      f"serif italic {noto / 'NotoSerif-Italic.ttf'}\n"
                      f"sans regular {courier / 'CourierPrime-Regular.ttf'}\n"
                      "characters U+0020-U+007E\n")
    image = work / "faces.bnfn"
    done = run(bn_font, "build", preset, "--out", image)
    expect(done.returncode == 0, f"bn-font build exited with {done.returncode}: {done.stderr!r}")
    asked = [f"U+{ord(character):04X}" for character in " " + LETTERS + CAPITAL_LETTERS.upper() + MARKS]
    # This script adds up a line's characters one at a time, so the text must
    # have only characters that no face kerns or joins. They include the
    # capitals that the tool draws for small capitals.
    for what in ("--kerning", "--ligatures"):
        done = run(bn_font, "info", image, what, *asked)
        expect(done.returncode == 0, f"bn-font info {what} exited with {done.returncode}: {done.stderr!r}")
        found = [line for line in done.stdout.decode().splitlines() if line.startswith("  ")]
        expect(not found, f"the image has {what[2:]} among the text's characters: {found[:3]}")
    done = run(bn_font, "info", image, "--glyphs", "U+0020-U+007E")
    expect(done.returncode == 0, f"bn-font info --glyphs exited with {done.returncode}: {done.stderr!r}")
    faces: dict = {}
    face = None
    for line in done.stdout.decode().splitlines():
        if head := FACE.match(line):
            face = {"line": int(head.group(4)), "advance": {}, "left": {}, "right": {}}
            faces[(head.group(1), head.group(2), int(head.group(3)))] = face
        elif glyph := GLYPH.match(line):
            face["advance"][int(glyph.group(1), 16)] = int(glyph.group(2))
            face["left"][int(glyph.group(1), 16)] = int(glyph.group(3))
            face["right"][int(glyph.group(1), 16)] = int(glyph.group(4))
    expect(len(faces) == 3 * len(SIZES), f"the image has {len(faces)} faces")
    for which, face in faces.items():
        expect(len(face["advance"]) == 95, f"{which} has {len(face['advance'])} of the image's characters")
    # The text uses only letters that have a different width in each face of the
    # same size, so that a line's width shows which face it is in.
    kinds = (("serif", "regular"), ("serif", "italic"), ("sans", "regular"))
    letters = "".join(letter for letter in LETTERS if all(
        len({(faces[(kind, style, size)]["advance"][ord(letter)] + 2) // 4 for kind, style in kinds}) == 3
        for size in SIZES))
    expect(len(letters) >= 3, f"the faces differ in the letters {letters!r} only")
    return image, faces, letters


# ---- The rules, calculated a second time ----

def step_for(reader: int, block: int, own: int) -> int:
    """Returns the step for text whose size is the reader's size scaled by two
    factors, each in thousandths."""
    wanted = reader * block * own // 1000
    return min(SIZES, key=lambda size: (abs(size * 1000 - wanted), size))


def face_for(faces: dict, reader: str, body: str | None, family: int, bits: int, step: int) -> tuple:
    bold, italic = bool(bits & 1), bool(bits & 2)
    kind = reader
    if family == MONO:
        kind = "mono"
    elif family == SCRIPT:
        italic = not italic
    elif body is not None and family in (UNSET, SERIF, SANS):
        named = "sans" if family == SANS else "serif"
        kind = named if body == reader else ("serif" if named == "sans" else "sans")
    styles = [name for name, has in (("bold-italic", bold and italic), ("bold", bold), ("italic", italic),
                                     ("regular", True)) if has]
    for tried in (kind, reader):
        for style in styles:
            if (tried, style, step) in faces:
                return (tried, style, step)
    raise Failure(f"no face for {kind} at {step}")


def pixels(length: tuple, reader: int, page: int) -> int:
    """Returns a length in pixels, rounded to the nearest. An em is the reader's
    size, and a book's pixel is a sixteenth of it."""
    return (length[0] * reader * 100 + length[1] * reader * 50 + length[2] * page + 3200) // 6400


def picture_pixels(length: tuple, reader: int, across: int) -> int:
    """Returns a length that a book declares for a picture, in pixels, rounded
    to the nearest. An em is the reader's size, a book's pixel is a pixel of the
    panel, and a percentage is of `across`. Returns 0, which declares nothing,
    for a length that is not positive."""
    return max((length[0] * reader * 100 + length[1] * 800 + length[2] * across + 3200) // 6400, 0)


def held(value: int, least: int, most: int) -> int:
    return max(least, min(most, value))


def blocks_of(chapter: dict, faces: dict, reader: str, size: int, body: str | None, limits: tuple) -> list[dict]:
    """Returns each block of a chapter as pages_tool.blocks_of() does, with the
    block's measures in the image's faces and the face of each of its
    characters."""
    blocks = pages_tool.blocks_of(chapter, *PAGE, limits=limits)
    page = PAGE[0] // 4
    number = -1
    taken: list[tuple] = []
    face = None
    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            number += 1
            block = blocks[number]
            said = block["style"]
            block["size"] = said["size"][0][0] if "size" in said else 1000
            block["faces"] = []
            block["small"] = []
            block["spacing"] = []
            # The pager first requests the measures of a run without any style,
            # so the face of that run is the block's own.
            face = face_for(faces, reader, body, UNSET, 0, step_for(size, block["size"], 1000))
            taken = [(face, 0)]
            small = False
            spacing = 0
        elif what == "style":
            _, bits, _, family, _, _, own, spacing = thing
            small = bool(bits & SMALL_CAPITALS)
            face = face_for(faces, reader, body, family & 7, bits, step_for(size, block["size"], own))
            spacing = spacing_for(spacing, block["size"], own, face[2], limits)
            if (face, spacing) not in taken:
                if len(taken) < MOST_FACES:
                    taken.append((face, spacing))
                else:
                    face, spacing = taken[0]
        elif what == "text":
            block["faces"] += [face] * len(thing[1])
            block["small"] += [small] * len(thing[1])
            block["spacing"] += [spacing] * len(thing[1])
        elif what == "picture":
            block["faces"].append(face)
            block["small"].append(False)
            block["spacing"].append(0)

    after_before = 0
    for block in blocks:
        said = block["style"]
        length = lambda name: pixels(said[name][0], size, page) if name in said else 0  # noqa: E731
        # Each margin is between zero and its limit. The indent is within its
        # own limit, and is added to the margin on the side where lines start,
        # but the line does not start past the page's edge. No line may be
        # narrower than a tenth of the page.
        most_margin, most_indent, most_space, least_line, most_line, _, _ = limits
        room = page - page // 10
        most = min(pages_tool.share(most_margin, page, page), room)
        margin_left, margin_right = pages_tool.centered(said, length("left"), length("right"), length("width"), page)
        left = held(margin_left, 0, most)
        right = held(margin_right, 0, min(most, room - left))
        indent = held(length("indent"), -pages_tool.share(most_indent, page, page),
                      pages_tool.share(most_indent, page, page))
        from_right = "direction" in said and said["direction"][0][0] != 0
        start = held((right if from_right else left) + indent, 0, room - (left if from_right else right))
        block["rest"] = (page - left - right) * 4
        block["first"] = (page - start - (left if from_right else right)) * 4
        # If the block specifies no line height, or zero (`line-height:
        # normal`), its lines are as far apart as the baselines of the regular
        # face of the reader's role at the step. Otherwise they are as far apart
        # as the block specifies, within limits that are in proportion to the
        # step. If the lower limit is above the upper one, the lower one
        # applies.
        step = step_for(size, block["size"], 1000)
        of_step = lambda thousandths: (step * thousandths + 500) // 1000  # noqa: E731
        line = faces[(reader, "regular", step)]["line"]
        if "line" in said and any(said["line"][0]):
            multiple, *amounts = said["line"][0]
            line = of_step(multiple) if multiple else pixels(tuple(amounts), size, page)
            line = max(line if most_line is None else min(line, of_step(most_line)), of_step(least_line or 0))
        if block["kind"] == PICTURE_BLOCK and block["pictures"] and block["pictures"][0][2] == 0:
            picture, declared_height, _, declared_width = block["pictures"][0]
            # A percentage of the width is of the block's lines, and a
            # percentage of the height has no effect. The picture keeps its
            # proportions within the size that the book declares, and is no
            # wider than the block's first line.
            across = max(block["first"] // 4, 1)
            wide_as = picture_pixels(declared_width, size, block["rest"] // 4)
            high_as = picture_pixels((declared_height[0], declared_height[1], 0), size, 0)
            line = high_as if high_as > 0 else 100
            if picture in chapter["sizes"] and all(chapter["sizes"][picture]):
                wide, high = chapter["sizes"][picture]
                line = high_as if high_as > 0 else high
                if wide_as > 0:
                    from_width = (high * wide_as + wide // 2) // wide
                    line = min(from_width, high_as) if high_as > 0 else from_width
                if line * wide > across * high:
                    line = high * across // wide
            line = min(line, PAGE[1])
        block["line"] = held(line, 1, 65535)
        most_space = min(pages_tool.share(most_space, PAGE[1], 65535), 65535)
        block["gap"] = 0 if block["carries"] else held(held(length("before"), 0, most_space) + after_before, 0, 65535)
        after_before = held(length("after"), 0, most_space)
    return blocks


def spacing_for(spacing: int, block: int, own: int, step: int, limits: tuple) -> int:
    """Returns the pixels that letter spacing adds after each character of a run
    laid out at `step`, or removes if it is negative.

    The spacing is in thousandths of the reader's size, and so is the run's
    wanted size, which is its block's size scaled by `own`. The spacing is in
    the same proportion to the step as to the wanted size. Its limits are in
    proportion to the step. The function rounds the spacing and the limits to
    the nearest pixel.
    """
    widest, tightest = ((limit * step + 500) // 1000 if limit is not None else 32767 for limit in limits[5:])
    return held(math.floor(Fraction(spacing * 1000 * step, max(block * own, 1)) + Fraction(1, 2)), -tightest, widest)


def step(face: dict, character: int, following: int | None, spacing: int) -> int:
    """Returns how far the pen moves after `character` in `face`: a whole number
    of pixels, in quarters of a pixel.

    The distance is the character's advance, plus how far right `bn-font` moved
    its right side, less how far right it moved the left side of `following`.
    `following` is the next character in the same stretch of a word, or None.
    The function rounds the distance to the nearest pixel, and a half up.
    Neither the distance nor its sum with the run's letter spacing, in pixels,
    is below zero.
    """
    sixty_fourths = face["advance"][character] * 16 + face["right"][character]
    if following is not None:
        sixty_fourths -= face["left"][following]
    return max((max(sixty_fourths, 0) + 32) // 64 + spacing, 0) * 4


def width_in(faces: dict):
    """Returns a function that returns the width of a line: the sum of its
    characters, each in its own face and measured with the next character of the
    same word and face.

    The tool lays out a word wider than the block's narrowest line one character
    at a time, so the function then measures each of its characters alone. It
    returns None for a line with a picture, because no face has the character
    that represents a picture.
    """
    def width_of(block: dict, line: dict) -> int | None:
        # No face has small capitals, so the tool draws a lowercase letter in
        # small capitals as its capital.
        characters = [c - 32 if small and ord("a") <= c <= ord("z") else c
                      for c, small in zip(block["characters"], block["small"])]
        of = block["faces"]
        narrowest = min(block["first"], block["rest"])

        def in_word(at: int, nearby: int) -> bool:
            return (0 <= nearby < len(characters) and of[nearby] == of[at] and
                    block["spacing"][nearby] == block["spacing"][at] and characters[nearby] != ord(" ") and
                    characters[nearby] in faces[of[at]]["advance"])

        width = 0
        for offset in range(line["begin"], line["end"]):
            character = characters[offset]
            if character == pages_tool.PICTURE:
                return None
            face = faces[of[offset]]
            spacing = block["spacing"][offset]
            if character == ord(" "):
                width += step(face, character, None, spacing)
                continue
            begin, end = offset, offset + 1
            while in_word(offset, begin - 1):
                begin -= 1
            while in_word(offset, end):
                end += 1
            word = list(characters[begin:end])
            whole = sum(step(face, c, after, spacing) for c, after in zip(word, word[1:] + [None]))
            alone = whole > narrowest or offset + 1 >= line["end"] or offset + 1 >= end
            width += step(face, character, None if alone else characters[offset + 1], spacing)
        return width
    return width_of


def text_by_class(chapters: dict) -> list[int]:
    """Returns the number of characters in each class of face, in the text of
    the imported chapters without their headings."""
    count = [0] * 8
    for chapter in chapters.values():
        if chapter is None:
            continue
        kind, family = 0, UNSET
        for thing in chapter["things"]:
            if thing[0] == "block":
                kind, family = thing[1], UNSET
            elif thing[0] == "style":
                family = thing[3] & 7
            elif thing[0] == "text" and kind != HEADING:
                count[family] += len(thing[1])
    return count


def body_of(chapters: dict, enough: int) -> str | None:
    """Returns the class of the book's body text. It is sans if more of the
    imported chapters' text, without headings, names a sans face than names a
    serif face or no face. Returns None if a chapter has not been imported and
    the others have fewer than `enough` characters of those three kinds."""
    count = text_by_class(chapters)
    if any(chapter is None for chapter in chapters.values()) and count[UNSET] + count[SERIF] + count[SANS] < enough:
        return None
    return "sans" if count[SANS] > count[UNSET] + count[SERIF] else "serif"


# ---- Chapters ----

def some_words(rng: random.Random, size: int, letters: str) -> bytes:
    text = ""
    while len(text) < size:
        text += "".join(rng.choice(letters) for _ in range(1 + rng.randrange(9)))
        if rng.random() < 0.15:
            text += rng.choice(MARKS)
        text += "\n" if rng.random() < 0.02 else " " * (1 + (rng.random() < 0.1))
    return text.encode()


def make_chapter(seed: int, blocks: int, sans: bool, letters: str) -> dict:
    """Returns a chapter from segment_tool.make_chapter() with text of letters
    that the image neither kerns nor joins, without inline pictures or cells,
    and with sizes near the reader's. If `sans` is true, most of the text is in
    a style that names a sans face."""
    rng = random.Random(seed)
    spacings = random.Random(seed)
    chapter = segment_tool.make_chapter(seed, blocks, [], False)
    things: list[tuple] = []
    # The runs in small capitals use the letters whose capitals the faces do not
    # kern.
    capitals = "".join(letter for letter in letters if letter in CAPITAL_LETTERS) or CAPITAL_LETTERS
    small = False
    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            small = False
            # This chapter has no cells. e2e.PagesTool checks rows laid out side
            # by side, in the made-up face.
            style = {name: value for name, value in thing[4].items() if name not in ("table", "starts")}
            if "size" in style:
                wanted = rng.choice([500, 700, 800, 1000, 1100, 1150, 1300, 1310, 1500, 2000])
                style["size"] = ((wanted,), style["size"][1])
            things.append((*thing[:4], style))
            if sans and rng.random() < 0.9 and thing[1] not in (PICTURE_BLOCK, 5):
                things.append(("style", 0, 0, SANS, True, 0, 1000, 0))
        elif what == "text":
            text = some_words(rng, len(thing[1]), capitals if small else letters)
            if things[-1][0] == "text":
                things[-1] = ("text", things[-1][1] + text)
            else:
                things.append(("text", text))
        elif what == "style":
            family = thing[3]
            if sans and family in (UNSET, SERIF) and rng.random() < 0.9:
                family = SANS
            # Some blocks have more faces than the measure has numbers for,
            # because of their style bits and sizes. The letter spacing is none,
            # less than a pixel, or past a limit, among others.
            spacing = spacings.choice([0, 0, 0, 10, 50, 120, 200, 600, 4000, -20, -50, -100, -300])
            things.append((what, thing[1], thing[2], family, *thing[4:7], spacing))
            small = bool(thing[1] & SMALL_CAPITALS)
        elif what == "picture" and thing[2] & 1:
            continue  # An inline picture.
        else:
            things.append(thing)
    chapter["things"] = things
    chapter["state"] = "whole"
    return chapter


def many_faces_chapter(letters: str) -> dict:
    """Returns a chapter with a block whose runs have more faces than the
    measure has numbers for, and then a block that uses all of the numbers
    again."""
    things: list[tuple] = [("block", 1, 0, 10, {})]
    # These sizes reach every step, whichever step the reader's size is.
    runs = [(bits, family, size) for size in (600, 770, 1000, 1300, 1700) for family in (UNSET, SANS)
            for bits in (0, 2)]
    for bits, family, size in runs:
        things += [("style", bits, 0, family, True, 0, size, 0),
                   ("text", some_words(random.Random(size + bits), 30, letters))]
    things += [("end",), ("block", 1, 0, 20, {})]
    for bits, family, size in reversed(runs):
        things += [("style", bits, 0, family, True, 0, size, 0),
                   ("text", some_words(random.Random(size + family), 30, letters))]
    things += [("end",), ("block", 1, 0, 30, {})]
    # A block with one face, and more amounts of letter spacing than there are
    # numbers.
    for spacing in (60, 120, 180, 240, 300, 360, 420, 480, 540, 0, -60, 120):
        things += [("style", 0, 0, 0, False, 0, 1000, spacing),
                   ("text", some_words(random.Random(spacing), 30, letters))]
    things += [("end",)]
    return {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {}, "things": things}


def tiny_chapter(sans: bool) -> dict:
    things = [("block", 1, 0, 10, {})] + ([("style", 0, 0, SANS, True, 0, 1000, 0)] if sans else []) + \
             [("text", b"one line and no more"), ("end",)]
    return {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {}, "things": things}


def plain_chapter(letters: str) -> dict:
    """Returns a chapter of paragraphs without markers, rules, underlines, drop
    caps, or pictures, so that every glyph drawn is a character of a line's
    text. Its letters are those that the image neither kerns nor joins."""
    rng = random.Random(30)
    things: list[tuple] = []
    for _ in range(8):
        words = " ".join("".join(rng.choice(letters) for _ in range(1 + rng.randrange(8))) for _ in range(40))
        things += [("block", 1, 0, 10, {}), ("text", words.encode()), ("end",)]
    return {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {}, "things": things}


def read_png(path: Path) -> tuple[int, int, list[int]]:
    """Reads a PNG of 2-bit gray, as bn-pages --image writes it. Returns its
    width, its height, and the level of each pixel, row by row, from 0 for black
    to 3 for white. The function uses zlib and its own code for the five
    filters, and none of the tool's code."""
    data = path.read_bytes()
    expect(data[:8] == b"\x89PNG\r\n\x1a\n", f"{path.name} is not a PNG")
    at, idat, header = 8, b"", None
    while at < len(data):
        length = int.from_bytes(data[at:at + 4], "big")
        kind, body = data[at + 4:at + 8], data[at + 8:at + 8 + length]
        if kind == b"IHDR":
            header = body
        elif kind == b"IDAT":
            idat += body
        at += 12 + length
    expect(header is not None, f"{path.name} has no header")
    width, height = int.from_bytes(header[0:4], "big"), int.from_bytes(header[4:8], "big")
    expect(header[8:13] == bytes([2, 0, 0, 0, 0]), f"{path.name} is not 2-bit gray: {header[8:13]!r}")
    raw = zlib.decompress(idat)
    stride = (width * 2 + 7) // 8
    rows: list[bytearray] = []
    previous = bytearray(stride)
    for y in range(height):
        kind, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            left, up = row[i - 1] if i else 0, previous[i]
            upleft = previous[i - 1] if i else 0
            if kind == 1:
                row[i] = (row[i] + left) & 0xFF
            elif kind == 2:
                row[i] = (row[i] + up) & 0xFF
            elif kind == 3:
                row[i] = (row[i] + (left + up) // 2) & 0xFF
            elif kind == 4:
                guess = left + up - upleft
                near = min((abs(guess - left), 0, left), (abs(guess - up), 1, up), (abs(guess - upleft), 2, upleft))
                row[i] = (row[i] + near[2]) & 0xFF
        rows.append(row)
        previous = row
    levels = [(rows[y][x // 4] >> (6 - 2 * (x % 4))) & 3 for y in range(height) for x in range(width)]
    return width, height, levels


def check_image(tool: str, bundle: Path, image: Path, work: Path) -> int:
    """Checks `bn-pages --image` on a chapter of plain paragraphs, for each
    simulated device, and the requests that the tool must refuse. Returns the
    number of pages drawn.

    Each character of the page's lines, and each hyphen at a line's end, must
    have one glyph, inside the margin and with the name of that character. All
    ink must be inside the glyphs' boxes, and every box must have ink. The
    tool's checksum must be that of the pixels in the PNG.
    """
    drawn = 0
    for device, panel, margin in (("x4", (480, 800), 8), ("x4", (480, 800), 40), ("x3", (528, 792), 24),
                                  ("t5", (540, 960), 24), ("a4", (552, 768), 8), ("a4lite", (552, 768), 8),
                                  ("metalio4", (480, 800), 8)):
        out = work / f"page-{device}-{margin}.png"
        ran = run(tool, "page", bundle, 0, "start", "--fonts", image, "--size", 26, "--device", device, "--margin",
                  margin, "--image", out, "--glyphs")
        what = f"the page drawn for the {device} with a margin of {margin}"
        said = ran.stdout.decode().splitlines()
        expect(ran.returncode == 0, f"{what}: bn-pages exited with {ran.returncode} {ran.stderr!r}")
        lines = [line for line in said if re.match(r"^\d+ \d+ \d+ ", line)]
        shown = re.fullmatch(r"image .*: (\d+)x(\d+), (\w+), margin (\d+), (\d) levels: glyphs (\d+), pictures 0 of 0, "
                             r"checksum ([0-9a-f]{8})", next((line for line in said if line.startswith("image ")), ""))
        expect(shown is not None, f"{what}: bn-pages printed {said[-3:]!r}")
        boxes = [tuple(int(n) for n in line.split()[1:5]) for line in said if line.startswith("glyph ")]
        names = [line.split(maxsplit=5)[5] for line in said if line.startswith("glyph ")]
        expect(not any(line.endswith(" bitmap") for line in said if line.startswith("glyph ")), f"{what}: bitmaps")
        width, height, levels = read_png(out)
        expect((width, height) == panel and (int(shown.group(1)), int(shown.group(2))) == panel,
               f"{what}: the PNG is {width}x{height}, and bn-pages reports {shown.group(1)}x{shown.group(2)}")
        expect(f"{zlib.crc32(bytes(levels)):08x}" == shown.group(7),
               f"{what}: the checksum that bn-pages prints does not match the PNG's pixels")
        characters = sum(len(line.split("|", 1)[1].replace(" ", "")) + ("h" in line.split()[6]) for line in lines)
        expect(len(boxes) == int(shown.group(6)) == characters,
               f"{what}: {len(boxes)} glyphs listed, {shown.group(6)} reported, {characters} characters on its lines")
        # A glyph's bitmap may extend a pixel or two past its line.
        slack = 3
        inside = [margin - slack <= x and x + w <= width - margin + slack and margin - slack <= y and
                  y + h <= height - margin + slack for x, y, w, h in boxes]
        outside = [box for box, good in zip(boxes, inside) if not good]
        expect(not outside, f"{what}: glyphs outside the margin: {outside[:3]}")
        covered = bytearray(width * height)
        inked = 0
        for x, y, w, h in boxes:
            ink = False
            for row in range(y, y + h):
                covered[row * width + x:row * width + x + w] = b"\x01" * w
                ink = ink or min(levels[row * width + x:row * width + x + w]) < 3
            inked += ink
        expect(inked == len(boxes), f"{what}: {len(boxes) - inked} glyphs' boxes have no ink")
        stray = sum(1 for i, level in enumerate(levels) if level < 3 and not covered[i])
        expect(stray == 0, f"{what}: {stray} pixels of ink in no glyph's box")
        # The tool places the glyphs in the order of the text. The text is in
        # one face and on whole pixels, so a character must look the same
        # everywhere, if no other box overlaps its box.
        order = "".join(line.split("|", 1)[1].replace(" ", "") + ("-" if "h" in line.split()[6] else "")
                        for line in lines)
        # Each name has the text's face and the character. A hyphen at a line's
        # end is U+002D, because the image has no U+2010.
        named = [f"serif regular 26 U+{ord(character):04X}" for character in order]
        wrong = [(k, name, should) for k, (name, should) in enumerate(zip(names, named)) if name != should]
        expect(len(names) == len(named) and not wrong, f"{what}: glyphs whose names differ from the text: {wrong[:3]}")
        looks: dict[str, set] = {}
        for k, (x, y, w, h) in enumerate(boxes):
            alone = not any(x < ox + ow and ox < x + w and y < oy + oh and oy < y + h
                            for j, (ox, oy, ow, oh) in enumerate(boxes) if j != k)
            if alone:
                looks.setdefault(order[k], set()).add((w, h, bytes(v for row in range(y, y + h)
                                                                    for v in levels[row * width + x:row * width + x + w])))
        differ = sorted(character for character, seen in looks.items() if len(seen) > 1)
        expect(len(looks) >= len(set(order)) - 2 and not differ,
               f"{what}: {differ} are drawn differently in different places, of {len(looks)} characters that "
               "stand alone")
        drawn += 1
    for wrong, said in ((["--fonts", image, "--width", 1000], b"--width, --height and --most-lines are not allowed"),
                        (["--fonts", image, "--most-lines", 200], b"--width, --height and --most-lines are not allowed"),
                        ([], b"it needs --fonts"),
                        (["--fonts", image, "--device", "none"], b"no device named none; the devices are x4, x3, t5, a4, a4lite, metalio4")):
        ran = run(tool, "page", bundle, 0, "start", *wrong, "--image", work / "refused.png")
        expect(ran.returncode == 1 and said in ran.stderr and not (work / "refused.png").exists(),
               f"bn-pages did not reject --image with {wrong}: {ran.returncode} {ran.stderr!r}")
    ran = run(tool, "walk", bundle, 0, "--fonts", image, "--image", work / "refused.png")
    expect(ran.returncode == 1 and b"draws one page" in ran.stderr,
           f"bn-pages did not reject --image with walk: {ran.returncode}")
    return drawn


def check_hyphens(tool: str, bundle_tool: str, bundle: Path, number: int, image: Path, table: str, faces: dict,
                  work: Path, spacing: int) -> int:
    """Checks a chapter of long words on a narrow page, in the sans, which kerns
    nothing. `spacing` is the letter spacing in thousandths of the reader's
    size. Returns the number of lines that end with a hyphen.

    With a table, the tool must break words, and a line that ends inside a word
    must be as wide as its letters and the hyphen. Without a table, the tool
    must add no hyphen.
    """
    words = b"international understanding representation hyphenation characteristically considerable " * 12
    chapter = {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {},
               "things": [("block", 1, 0, 10, {}), ("style", 0, 0, 0, False, 0, 1000, spacing), ("text", words),
                          ("end",)]}
    described = work / "hyphens.txt"
    described.write_bytes(to_text(chapter))
    wrote = run(bundle_tool, "write-chapter", bundle, number, described)
    expect(wrote.returncode == 0, f"write-chapter {number} exited with {wrote.returncode}: {wrote.stderr.decode()!r}")
    face = faces[("sans", "regular", 26)]
    apart = spacing_for(spacing, 1000, 1000, 26, pages_tool.LIMITS)
    geometry = ["--fonts", image, "--face", "sans", "--size", 26, "--width", 800, "--height", PAGE[1],
                *pages_tool.spacing(pages_tool.LIMITS)]
    broken = 0
    for with_table in (False, True):
        printed = pages_tool.lines_printed(tool, bundle, number, geometry + (["--table", table] if with_table else []))
        lines = printed[0][1]
        expect(b"".join(line["text"] for line in lines).replace(b" ", b"") == words.replace(b" ", b""),
               "the words are not all on the lines, in order")
        # Without the table, the tool divides a word wider than the line
        # anywhere, and lays out its characters one at a time. With the table,
        # every piece between two places where a line may end fits on a line.
        narrowest = 800 if not with_table else 0xFFFF
        block = {"characters": words, "faces": [("sans", "regular", 26)] * len(words), "small": [False] * len(words),
                 "spacing": [apart] * len(words), "first": narrowest, "rest": narrowest}
        for index, line in enumerate(lines):
            expect(words[line["begin"]:line["end"]] == line["text"],
                   f"line {index} of the long words does not match its text")
            width = width_in(faces)(block, line)
            if line["hyphen"]:
                # The last letter is measured with the hyphen as the next
                # character, and the hyphen alone.
                last = words[line["end"] - 1]
                width += step(face, last, ord("-"), apart) - step(face, last, None, apart) + \
                    step(face, ord("-"), None, apart)
            expect(line["width"] == width, f"line {index} of the long words is {line['width']} wide, but its glyphs "
                   f"add up to {width}")
            expect(line["width"] <= 800, f"line {index} of the long words is {line['width']} wide")
            broken += 1 if line["hyphen"] else 0
        expect((broken > 5) == with_table, f"{broken} lines end inside a word, {'with' if with_table else 'without'} "
               "a table")

    # The same words in one of the chapter's languages. The tool must break them
    # only if the table is for that language, whichever tag names it.
    for tag, wanted in ((b"de", False), (b"EN-gb", True), (b"enm", False), (b"eng", True)):
        chapter = {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [tag], "sizes": {},
                   "things": [("block", 1, 0, 10, {}), ("style", 0, 0, 0, False, 1, 1000, 0), ("text", words), ("end",)]}
        described.write_bytes(to_text(chapter))
        wrote = run(bundle_tool, "write-chapter", bundle, number, described)
        expect(wrote.returncode == 0,
               f"write-chapter {number} exited with {wrote.returncode}: {wrote.stderr.decode()!r}")
        lines = pages_tool.lines_printed(tool, bundle, number, geometry + ["--table", table])[0][1]
        some = sum(1 for line in lines if line["hyphen"])
        expect((some > 5) == wanted, f"{some} lines end inside a word of text in {tag.decode()}")
    return broken


def check_store(tool: str, bundle: Path, image: Path, work: Path, bn_font: str, courier: Path) -> int:
    """Checks the file of a glyph store that `bn-pages glyphs --store` fills,
    with a second reader of its layout. Returns the number of glyphs that the
    first image stored.

    The store must hold exactly the glyphs that the tool reports as new to the
    book, each with its metrics and a bitmap of the reported size. A second
    reading must find every glyph and write nothing. A second fonts image must
    find its own glyphs in the same store.

    The tool must fail, and leave the file unchanged, if a stored glyph's
    metrics differ from the image's, and if the file is not a store of the
    current format.
    """
    store = work / "store.bin"
    store.unlink(missing_ok=True)
    arguments = (tool, "glyphs", bundle, "--fonts", image, "--device", "x4", "--store", store, "--store-kb", 256)
    first = run(*arguments)
    expect(first.returncode == 0, f"glyphs --store exited with {first.returncode}: {first.stderr.decode()!r}")
    said = first.stdout.decode().splitlines()
    image_crc = zlib.crc32(image.read_bytes())
    faces = {}
    for line in said:
        face = re.fullmatch(r"face (\d+): role (\d+) style (\d+) size (\d+) glyphs \d+", line)
        if face:
            number = int(face.group(1))
            faces[number] = (zlib.crc32(number.to_bytes(4, "little"), image_crc), int(face.group(4)))
    fresh = [tuple(int(part) for part in glyph.split("."))
             for line in said if line.startswith("page ") for glyph in line.split(" new:")[1].split()]
    placed = sum(int(re.search(r" placed (\d+) ", line).group(1)) for line in said if line.startswith("page "))
    expect(fresh and len(store.read_bytes()) == 256 * 1024, f"the book placed {len(fresh)} glyphs")
    read = glyph_store.Store(store.read_bytes())
    expect(read.groups == 8, f"a store of 256 KiB has {read.groups} groups")
    examined = 0
    for face, index, picture, _ in fresh:
        font, size = faces[face]
        found = read.find(font, index, size, 1)
        expect(found is not None, f"glyph {index} of face {face} is not in the store")
        value, _, steps = found
        examined += steps
        width, height = value[2], value[3]
        expect(len(value) == 8 + picture and picture == (width * height * 2 + 7) // 8,
               f"glyph {index} of face {face}: {len(value)} bytes stored for a picture of {picture}, "
               f"{width} by {height}")
    held = read.values()
    expect(len(held) == len(fresh), f"the store holds {len(held)} values for {len(fresh)} glyphs")
    filled = sum(read.records_end(number) - read.table_end for number in range(read.groups) if read.is_open(number))
    opened = sum(read.is_open(number) for number in range(read.groups))
    lines = [line for line in said if line.startswith("store: ")]
    expect(lines[0].startswith(f"store: lookups {placed}, ")
           and lines[1].startswith(f"store: stored {len(fresh)}, 0 of them")
           and lines[1].endswith("groups erased 0, in 0 erases")
           and lines[2].endswith("glyphs that differ from the image's 0")
           and lines[3] == (f"store: holds {len(fresh)} glyphs in {opened} of 8 groups; their records fill "
                            f"{filled} of {8 * (read.group_bytes - read.table_end)} bytes"),
           f"the tool reported {lines!r}; the second reader finds {len(fresh)} glyphs in {opened} groups, "
           f"{filled} bytes of records, for {placed} glyphs placed")
    # The tool must report the bytes of a header for each group, and of a record
    # and a slot for each glyph.
    wrote = opened * 16 + sum(19 + len(value) + 8 for _, _, value in held)
    writes = opened + sum(1 + (19 + len(value) + 255) // 256 for _, _, value in held)
    expect(f"store: wrote {wrote} bytes in {writes} writes; " in lines[2],
           f"the tool reported {lines[2]!r}, and the store's file holds {wrote} written bytes")

    # In the second reading, the tool must find every glyph, and leave the file
    # unchanged.
    before = store.read_bytes()
    again = run(*arguments)
    expect(again.returncode == 0, f"glyphs --store exited with {again.returncode} the second time")
    lines = [line for line in again.stdout.decode().splitlines() if line.startswith("store: ")]
    looked = re.fullmatch(rf"store: lookups {placed}, slots examined (\d+), at most (\d+) for a lookup", lines[0])
    expect(looked is not None and placed <= int(looked.group(1)) <= placed * int(looked.group(2))
           and int(looked.group(2)) <= glyph_store.MOST_PROBES
           and lines[1].startswith("store: stored 0, ") and lines[2].startswith("store: wrote 0 bytes in 0 writes;")
           and store.read_bytes() == before,
           f"the second reading reported {lines!r}")
    expect(len(fresh) <= examined <= len(fresh) * glyph_store.MOST_PROBES,
           f"the second reader examined {examined} slots for {len(fresh)} glyphs")

    # A second image with the same roles, styles, and sizes, but another font
    # for the regular serif. Each image must find its own glyphs in the same
    # store.
    preset = work / "custom.preset"
    preset.write_text(re.sub(r"^serif regular .*", lambda _: f"serif regular {courier / 'CourierPrime-Regular.ttf'}",
                             (work / "faces.preset").read_text(), flags=re.MULTILINE))
    custom = work / "custom.bnfn"
    built = run(bn_font, "build", preset, "--out", custom)
    expect(built.returncode == 0, f"building the second image failed: {built.stderr!r}")
    changed = (tool, "glyphs", bundle, "--fonts", custom, "--device", "x4", "--store", store)
    other = run(*changed)
    expect(other.returncode == 0 and re.search(rb"store: stored [1-9]", other.stdout),
           f"the second image did not populate the shared store: {other.stdout[-300:]!r}")
    for trial in (arguments, changed):
        repeated = run(*trial)
        expect(repeated.returncode == 0 and b"store: stored 0," in repeated.stdout,
               f"reading the shared store with {trial[4]}: {repeated.stdout[-300:]!r}")

    # Changes the metrics of a stored glyph: swaps its width and height, which
    # keeps the bitmap's length, or changes how far a side moved. The record
    # gets a correct CRC, so the tool can detect the change only by comparing
    # the metrics.
    group, key, value = next(item for item in held if item[2][2] != item[2][3])
    record = before.index(key + len(value).to_bytes(2, "little") + value, group * read.group_bytes)
    at = record + 14
    tail = at + len(value)
    for field in (2, 6, 7):
        damaged = bytearray(before)
        if field == 2:
            damaged[at + 2:at + 4] = value[2:4][::-1]
        else:
            damaged[at + field] ^= 1
        damaged[tail:tail + 4] = zlib.crc32(damaged[record:tail]).to_bytes(4, "little")
        store.write_bytes(damaged)
        checked = run(*arguments)
        expect(checked.returncode == 1 and re.search(rb"glyphs that differ from the image's [1-9]", checked.stdout)
               and store.read_bytes() == damaged, f"the trial missed changed metrics at byte {field}")

    # The tool must refuse unrelated data and a store of another format version,
    # and must not overwrite them.
    old = bytearray(before)
    old[group * read.group_bytes + 4] = 1
    old[group * read.group_bytes + 12] = 254
    for contents in (b"X" * read.group_bytes, old):
        store.write_bytes(contents)
        refused = run(*arguments)
        expect(refused.returncode == 1 and b"not a recognized glyph store" in refused.stderr
               and store.read_bytes() == contents, f"unrecognized store: {refused.returncode} {refused.stderr!r}")

    # A store that is too small for one group.
    small = run(tool, "glyphs", bundle, "--fonts", image, "--device", "x4", "--store", work / "small.bin",
                "--store-kb", 16)
    expect(small.returncode == 1 and b"a glyph store needs at least 32768 bytes" in small.stderr,
           f"a store of 16 KiB: {small.returncode} {small.stderr!r}")
    return len(held)


def main() -> int:
    if len(sys.argv) != 8:
        print(__doc__, file=sys.stderr)
        return 2
    tool, bundle_tool, bn_font = sys.argv[1:4]
    noto, courier, table, work = Path(sys.argv[4]), Path(sys.argv[5]), sys.argv[6], Path(sys.argv[7])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        image, faces, letters = make_image(bn_font, noto, courier, work)
        book = epub_tool.books(work)[0]
        checked = set_lines = 0
        given_up = 0
        # A book whose body is serif, one whose body is sans, and one with a
        # chapter that has not been imported, whose body class is known only if
        # its imported chapters have enough text.
        for name, sans, whole in (("serif", False, True), ("sans", True, True), ("part", True, False)):
            bundle = work / f"{name}.bundle"
            ran = run(bundle_tool, "make", book, bundle, "--written", 1_795_000_000)
            expect(ran.returncode == 0, f"bn-bundle make exited with {ran.returncode}")
            documents = int(re.search(rb"documents=(\d+)", ran.stdout).group(1))
            expect(documents >= 6, f"the book has {documents} documents")
            chapters: dict = {0: make_chapter(21 if sans else 20, 10, sans, letters), 1: many_faces_chapter(letters),
                              2: make_chapter(23 if sans else 22, 10, sans, letters)}
            for number in range(3, documents):
                chapters[number] = tiny_chapter(sans)
            if not whole:
                chapters[documents - 1] = None
            for number, chapter in chapters.items():
                if chapter is None:
                    continue
                described = work / f"{name}-{number}.txt"
                # Adds the field that the importer writes for blocks in cells.
                described.write_bytes(to_text(segment_tool.with_starts(chapter)))
                wrote = run(bundle_tool, "write-chapter", bundle, number, described)
                expect(wrote.returncode == 0, f"write-chapter {number} exited with {wrote.returncode}: "
                       f"{wrote.stderr.decode()!r}")
            # The test passes the number of characters that settles the body
            # class of a book with a chapter that has not been imported. First
            # it passes one more than the book has, so the class is unknown, and
            # then exactly as many. If every chapter is imported, the class is
            # known whatever the number.
            counted = text_by_class(chapters)
            counted = counted[UNSET] + counted[SERIF] + counted[SANS]
            expect(counted > 0, f"the {name} book has no text to tell its body by")
            readers = (("serif", 26, counted + 1), ("sans", 20, counted + 1)) if name == "serif" else \
                      (("sans", 34, counted + 1), ("serif", 20, counted + 1)) if name == "sans" else \
                      (("serif", 34, counted + 1), ("serif", 34, counted))
            for reader, size, enough in readers:
                body = body_of(chapters, enough)
                known = whole or enough <= counted
                expect(body == (("sans" if sans else "serif") if known else None),
                       f"the {name} book's body is {body} where {enough} characters settle it")
                # Size 20 has no limits, and the other sizes have the test's
                # own.
                limits = pages_tool.NO_LIMITS if size == 20 else pages_tool.LIMITS
                geometry = ["--fonts", image, "--face", reader, "--size", size, "--width", PAGE[0], "--height",
                            PAGE[1], "--body-after", enough, *pages_tool.spacing(limits)]
                for number in (0, 1, 2):
                    blocks = blocks_of(chapters[number], faces, reader, size, body, limits)
                    what = (f"the {name} book read in the {reader} at {size}, its body settled by {enough} "
                            f"characters, chapter {number}")
                    lines = pages_tool.check_lines(what, pages_tool.lines_printed(tool, bundle, number, geometry),
                                                   blocks, width_in(faces))
                    set_lines += len(lines)
                    # Checks the pages of two chapters. The lines of the third
                    # are enough.
                    if number != 2:
                        checked += pages_tool.check_pages(tool, bundle, number, chapters[number],
                                                          pages_tool.units_of(lines, blocks), blocks, geometry, PAGE[1],
                                                          number, 2)
                # The walk of the chapter with many faces reports the faces that
                # the tool used.
                ran = run(tool, "walk", bundle, 1, *geometry)
                said = ran.stdout.decode().splitlines()
                expect(ran.returncode == 0 and len(said) == 6, f"walking the {name} book failed: {ran.returncode} "
                       f"{ran.stdout[-200:]!r} {ran.stderr!r}")
                first = re.fullmatch(r"set in the (serif|sans) at (\d+) px, the book's body (\w+): the setting "
                                     r"assigned a number a face (\d+) times,", said[0])
                second = re.fullmatch(r"and set (\d+) runs in their block's own face with every number in use, "
                                      r"(\d+) with no room to hold their face", said[1])
                expect(first is not None and second is not None, f"walking the {name} book printed {said[:2]!r}")
                expect((first.group(1), int(first.group(2)), first.group(3)) == (reader, size, body or "undetermined"),
                       f"walking the {name} book printed {said[0]!r}")
                # If the body class is known, the chapter's first block has nine
                # faces, one more than there are numbers.
                expect((int(second.group(1)) > 0) == (body is not None) and int(second.group(2)) == 0,
                       f"walking the {name} book printed {said[1]!r}")
                given_up += int(second.group(1))

        broken = sum(check_hyphens(tool, bundle_tool, work / "serif.bundle", 4, image, table, faces, work, spacing)
                     for spacing in (0, 120))

        plain = work / "plain.bundle"
        ran = run(bundle_tool, "make", book, plain, "--written", 1_795_000_000)
        expect(ran.returncode == 0, f"bn-bundle make exited with {ran.returncode}")
        (work / "plain-0.txt").write_bytes(to_text(plain_chapter(letters)))
        wrote = run(bundle_tool, "write-chapter", plain, 0, work / "plain-0.txt")
        expect(wrote.returncode == 0, f"write-chapter exited with {wrote.returncode}: {wrote.stderr.decode()!r}")
        drawn = check_image(tool, plain, image, work)
        stored = check_store(tool, work / "serif.bundle", image, work, bn_font, courier)

        # A size equally near two steps gets the smaller step. The tool must
        # also report a file that is not an image.
        for asked, step in ((30, 26), (31, 34), (1, 20), (500, 34)):
            ran = run(tool, "walk", work / "serif.bundle", 3, "--fonts", image, "--size", asked)
            expect(ran.returncode == 0 and ran.stdout.startswith(b"set in the serif at %d px, the book's body serif"
                                                                 % step),
                   f"a size of {asked}: {ran.returncode} {ran.stdout[:80]!r}")
        ran = run(tool, "walk", work / "serif.bundle", 3, "--fonts", work / "faces.preset")
        expect(ran.returncode == 1 and b"bad image" in ran.stderr and not ran.stdout,
               f"a file that is not an image: {ran.returncode} {ran.stderr!r}")
        ran = run(tool, "walk", work / "serif.bundle", 3, "--fonts", work / "none.bnfn")
        expect(ran.returncode == 1 and not ran.stdout, f"a missing image: {ran.returncode}")
        for wrong in (["--face", "mono"], ["--size", 0], ["--size"], ["--fonts"]):
            ran = run(tool, "walk", work / "serif.bundle", 3, *wrong)
            expect(ran.returncode == 2 and b"usage: " in ran.stderr, f"{wrong}: {ran.returncode}")
    except Failure as failure:
        print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-pages --fonts: {set_lines} lines set in an image's faces match a second computation, {checked} "
          f"pages match one that adds up heights, {given_up} runs set in their block's own face, {broken} lines "
          f"ended inside a word, {drawn} pages drawn as images, {stored} glyphs in a store that a second reader finds")
    return 0


if __name__ == "__main__":
    sys.exit(main())
