#!/usr/bin/env python3
"""End-to-end check of `bn-pages --fonts`, run by CTest.

With a fonts image, `bn-pages` lays out a chapter in the image's faces:
the firmware itself works out what a block amounts to on a page
(layout/face_setting.h), and measures the block's text in the faces
themselves (layout/face_measure.h). This script compares the result with
a second calculation that shares none of the code, for chapters that the
script makes up, in an image that `bn-font` makes of three fonts the build
downloads for its tests: Noto Sans as the serif's regular face and Noto
Serif Italic as its italic, so that no two faces of one size have the
same widths, and Courier Prime as the sans. The image has no bold, no
italic for the sans and no monospace face, so the tool uses the nearest
style and the role the reader chose in their place. The script compares:

  - the face each run of a block is in: the role that the book's body
    class, the reader's choice and the run's class amount to, upright or
    italic, at the step nearest the run's size; and the block's own face
    for a run that would be the block's ninth face, as a run in a face of
    the block with letter spacing of its own also counts. The face shows in a
    line's width: its characters added up, each by how far `bn-font info`
    says its face moves the pen, to the nearest pixel, and the run's letter
    spacing. The text uses only
    letters that no face of the image kerns or joins, which the script
    checks first;
  - what a block's record amounts to: how wide its lines may be, how high
    they are, and the spaces above and below, in pixels at the reader's
    size;
  - every page, the page above a line and the page entered at a place,
    against pages chosen by adding up the lines' heights, as pages_tool.py
    does for the made-up face;
  - all of these for a reader of the serif and a reader of the sans, at
    three sizes, in a book whose body is serif, one whose body is sans,
    and one with a chapter that has not been imported, whose body class
    is not known while its imported chapters have less text than settles
    it (`--body-after`) and is known once they have as much; and the body
    class that `bn-pages walk` reports, against a count made here;
  - with the hyphenation table TABLE, the tool breaks words, and a line
    that ends inside a word is as wide as its letters plus the face's
    hyphen. It breaks words in the book's own English, and in English
    written as another country's English or by its three-letter code, and
    does not break them in German or in Middle English, which the table is
    not for;
  - with --image, a page of plain paragraphs drawn for each simulated device
    and read back from the PNG with zlib. The page must be as large
    as the device's panel, with a glyph for each character of the page's
    lines and for each hyphen, each named as that character in the text's
    face and inside the margin; ink only in glyphs' boxes, and in every one
    of them; and a printed checksum that is that of its pixels. The script
    also checks what the tool refuses.

It also reads a book through a glyph store (`bn-pages glyphs --store`,
draw/glyph_store.h) and checks the store's file with a second reader of its
layout (reference/glyph_store.py): each glyph that the tool reports as new
to the book is in the store under its key, with a picture of the size
reported, the store holds nothing else, and the figures that the tool
prints are those that the file shows. A second image read through the same
store finds its own glyphs, a stored glyph whose metrics differ from the
image's fails the tool, and the tool refuses a file that is not a store of
the current format.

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
# The letters of a run in small capitals: the faces, which have no small
# capitals, draw them as capitals, and kern none of these capitals.
CAPITAL_LETTERS = "ehim"
PAGE = (1600, 600)  # How wide a page's text is, in quarters of a pixel, and how high, in pixels.
MOST_FACES = 8
UNSET, SERIF, SANS, MONO, SCRIPT, OTHER = range(6)
HEADING, PICTURE_BLOCK = 2, 4
FACE = re.compile(r"^(serif|sans|mono|fallback) +(regular|italic|bold|bold-italic) +(\d+) px: .* line (\d+),")
GLYPH = re.compile(r"^  U\+([0-9A-F]+): glyph \d+, advance (\d+),.* sides moved (-?\d+) and (-?\d+)$")


# ---- The image ----

def make_image(bn_font: str, noto: Path, courier: Path, work: Path) -> tuple[Path, dict, str]:
    """Returns the image; each of its faces by role, style and size, with how far apart its baselines are and how
    many quarters of a pixel each character moves the pen; and the letters that the text is made of."""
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
    # The second calculation adds up a line's characters one at a time, so
    # the text must use only characters that are neither kerned nor joined:
    # its letters, and the capitals that the faces, having no small
    # capitals, draw for the letters of a run in small capitals.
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
    # The text uses only the letters that no two faces of one size draw
    # equally wide, so that a width shows which face a run was laid out in.
    kinds = (("serif", "regular"), ("serif", "italic"), ("sans", "regular"))
    letters = "".join(letter for letter in LETTERS if all(
        len({(faces[(kind, style, size)]["advance"][ord(letter)] + 2) // 4 for kind, style in kinds}) == 3
        for size in SIZES))
    expect(len(letters) >= 3, f"the faces differ in the letters {letters!r} only")
    return image, faces, letters


# ---- The rules, calculated a second time ----

def step_for(reader: int, block: int, own: int) -> int:
    """The step at which text is laid out when its wanted size is the reader's size scaled by two factors, each in
    thousandths."""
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
    """A length in pixels, rounded to the nearest: an em is the reader's size, and a book's pixel a sixteenth of it."""
    return (length[0] * reader * 100 + length[1] * reader * 50 + length[2] * page + 3200) // 6400


def picture_pixels(length: tuple, reader: int, across: int) -> int:
    """A length that a book declares for a picture, in pixels, rounded to the nearest: an em is the reader's size, a
    book's pixel is one of the panel's, as the picture's own pixels are, and a percentage is of `across`. A length
    that is not positive is 0, which declares nothing."""
    return max((length[0] * reader * 100 + length[1] * 800 + length[2] * across + 3200) // 6400, 0)


def held(value: int, least: int, most: int) -> int:
    return max(least, min(most, value))


def blocks_of(chapter: dict, faces: dict, reader: str, size: int, body: str | None, limits: tuple) -> list[dict]:
    """Each block of a chapter as pages_tool.py has it, with what its record amounts to in the image's faces, and
    the face each of its characters is in."""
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
            # The face setting first asks about the run whose style
            # specifies nothing, and that run's face is the block's own.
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
        # Each margin is held between zero and its limit. The indent is held to its own limit and added to the margin
        # on the side where lines start, reaching back at most to the page's edge. No line may be narrower than a
        # tenth of the page.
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
        # Where the block specifies no line height, or zero, which is `line-height: normal`, lines are as far apart
        # as the baselines of the regular face of the role that the reader chose, at the step. Otherwise they are as
        # far apart as the block specifies, held to their limits in terms of the step, with the least winning where
        # the two cross.
        step = step_for(size, block["size"], 1000)
        of_step = lambda thousandths: (step * thousandths + 500) // 1000  # noqa: E731
        line = faces[(reader, "regular", step)]["line"]
        if "line" in said and any(said["line"][0]):
            multiple, *amounts = said["line"][0]
            line = of_step(multiple) if multiple else pixels(tuple(amounts), size, page)
            line = max(line if most_line is None else min(line, of_step(most_line)), of_step(least_line or 0))
        if block["kind"] == PICTURE_BLOCK and block["pictures"] and block["pictures"][0][2] == 0:
            picture, declared_height, _, declared_width = block["pictures"][0]
            # A percentage of the width is of the block's lines, and one of the height counts for nothing. The
            # picture keeps its shape within what the book declares, and is no wider than the block's first line.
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
    """The pixels that letter spacing adds after each character of a run laid out at `step`, or takes away where they
    are negative. The spacing and the run's wanted size are both in thousandths of the reader's size, and the run's
    size is its block's scaled by `own`; the spacing is in the same proportion to the step as to the wanted size. It is
    held to the limits in terms of the step, and each is rounded to the nearest pixel."""
    widest, tightest = ((limit * step + 500) // 1000 if limit is not None else 32767 for limit in limits[5:])
    return held(math.floor(Fraction(spacing * 1000 * step, max(block * own, 1)) + Fraction(1, 2)), -tightest, widest)


def step(face: dict, character: int, following: int | None, spacing: int) -> int:
    """How far the pen moves after `character` in `face`, in quarters of a pixel but always a whole number of
    pixels. It is the character's advance, less how much nearer `bn-font` moved its right side and the left side
    of `following` (the character after it in the same stretch of a word, or None), in 64ths of a pixel. The result
    is rounded to the nearest pixel, with a half rounding up, and is never below zero; nor is its sum with the run's
    letter spacing, in pixels."""
    sixty_fourths = face["advance"][character] * 16 + face["right"][character]
    if following is not None:
        sixty_fourths -= face["left"][following]
    return max((max(sixty_fourths, 0) + 32) // 64 + spacing, 0) * 4


def width_in(faces: dict):
    """Returns a function that works out how wide a line is: its characters added up, each in its own face and
    each measured with the one after it in the same word and face. A word wider than the block's narrowest line is
    laid out a character at a time, so each of its characters is then measured by itself. The function returns
    None for a line with a picture on it, which is drawn as a character that the face lacks."""
    def width_of(block: dict, line: dict) -> int | None:
        # A lowercase letter in small capitals is drawn as its capital, since no face has small capitals.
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
    """How many characters of the imported chapters' text, headings aside, are in each class of face."""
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
    """The book's body class: sans where more of the text of its imported chapters, headings aside, is in a sans
    face than in a serif face and in no named face together; and None while a chapter has not been imported and the
    others have fewer than `enough` characters in those three kinds of face."""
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
    """A chapter as segment_tool.py makes one up, with its text made of the letters that the image neither kerns
    nor joins, no picture among its words, no block in a cell, and sizes near the reader's. In a book whose body is
    to be sans, most of the text is in a style that names a sans face."""
    rng = random.Random(seed)
    spacings = random.Random(seed)
    chapter = segment_tool.make_chapter(seed, blocks, [], False)
    things: list[tuple] = []
    # A run in small capitals is written in the letters whose capitals the faces do not kern.
    capitals = "".join(letter for letter in letters if letter in CAPITAL_LETTERS) or CAPITAL_LETTERS
    small = False
    for thing in chapter["things"]:
        what = thing[0]
        if what == "block":
            small = False
            # No block is in a cell: e2e.PagesTool checks rows laid out side by side, in the made-up face.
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
            # Now and then, more faces in a block than the measure has
            # numbers for: style bits and sizes that amount to many faces.
            # And letter spacing of every kind: none, some that comes to less than a pixel, and some past each limit.
            spacing = spacings.choice([0, 0, 0, 10, 50, 120, 200, 600, 4000, -20, -50, -100, -300])
            things.append((what, thing[1], thing[2], family, *thing[4:7], spacing))
            small = bool(thing[1] & SMALL_CAPITALS)
        elif what == "picture" and thing[2] & 1:
            continue  # A picture among the words.
        else:
            things.append(thing)
    chapter["things"] = things
    chapter["state"] = "whole"
    return chapter


def many_faces_chapter(letters: str) -> dict:
    """A block whose runs amount to more faces than the measure has numbers for, and a block after it that uses all
    the numbers again."""
    things: list[tuple] = [("block", 1, 0, 10, {})]
    # Sizes that reach every step, whichever step the reader's size is.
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
    # And a block of one face in more amounts of letter spacing than there are numbers.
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
    """Paragraphs of words made of the letters that the image neither kerns nor joins, and nothing else: no marker,
    rule, underline, drop cap or picture, so that every glyph drawn is a character of a line's text."""
    rng = random.Random(30)
    things: list[tuple] = []
    for _ in range(8):
        words = " ".join("".join(rng.choice(letters) for _ in range(1 + rng.randrange(8))) for _ in range(40))
        things += [("block", 1, 0, 10, {}), ("text", words.encode()), ("end",)]
    return {"state": "whole", "reason": 0, "source_bytes": 100, "languages": [], "sizes": {}, "things": things}


def read_png(path: Path) -> tuple[int, int, list[int]]:
    """A PNG of 2-bit gray, as bn-pages --image writes one: its width, its height and each pixel's level, from 0 for
    black to 3 for white, row by row. The function reads it with none of the tool's code: with zlib, undoing the
    five filters itself."""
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
    """Checks `bn-pages --image` on a chapter of plain paragraphs. The page is as large as the device's panel, and
    each glyph lies on the panel inside the margin. There is one glyph for each character of the page's lines and
    for the hyphen of a line that ends inside a word, each named as that character in the text's face. Every pixel
    with ink lies in a glyph's box, every box has ink, and the checksum that the tool prints is that of the pixels
    the PNG holds. Then the function checks what the tool refuses."""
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
        expect(not any(line.endswith(" own") for line in said if line.startswith("glyph ")), f"{what}: own pictures")
        width, height, levels = read_png(out)
        expect((width, height) == panel and (int(shown.group(1)), int(shown.group(2))) == panel,
               f"{what}: the PNG is {width}x{height}, and bn-pages reports {shown.group(1)}x{shown.group(2)}")
        expect(f"{zlib.crc32(bytes(levels)):08x}" == shown.group(7),
               f"{what}: the checksum that bn-pages prints does not match the PNG's pixels")
        characters = sum(len(line.split("|", 1)[1].replace(" ", "")) + ("h" in line.split()[6]) for line in lines)
        expect(len(boxes) == int(shown.group(6)) == characters,
               f"{what}: {len(boxes)} glyphs listed, {shown.group(6)} reported, {characters} characters on its lines")
        # A glyph may stand a pixel or two past its line, as its picture does past the pen.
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
        # The tool places the glyphs in the order of the text, so each is a character of a line, or the line's
        # hyphen. The text is in one face, on whole pixels, so a character looks the same wherever it stands, in a
        # box that no other box overlaps.
        order = "".join(line.split("|", 1)[1].replace(" ", "") + ("-" if "h" in line.split()[6] else "")
                        for line in lines)
        # Each glyph is named as the character of the text that it stands for, in the text's face; a line's hyphen
        # is named U+002D, because the image has no U+2010.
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
    """A chapter of long words in the sans, which kerns nothing, on a narrow page, with `spacing` thousandths of the
    reader's size after each letter. With a table, the tool breaks words, and a line that ends inside a word is as wide
    as its letters plus the hyphen; without a table, the tool breaks no word. Returns how many lines ended inside a
    word."""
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
        # Without the table, the tool cuts a word wider than the line anywhere, and lays out its characters by
        # themselves; with the table, every piece between the places where a line may end fits on a line.
        narrowest = 800 if not with_table else 0xFFFF
        block = {"characters": words, "faces": [("sans", "regular", 26)] * len(words), "small": [False] * len(words),
                 "spacing": [apart] * len(words), "first": narrowest, "rest": narrowest}
        for index, line in enumerate(lines):
            expect(words[line["begin"]:line["end"]] == line["text"],
                   f"line {index} of the long words does not match its text")
            width = width_in(faces)(block, line)
            if line["hyphen"]:
                # The last letter is measured with the hyphen after it, and the hyphen by itself.
                last = words[line["end"] - 1]
                width += step(face, last, ord("-"), apart) - step(face, last, None, apart) + \
                    step(face, ord("-"), None, apart)
            expect(line["width"] == width, f"line {index} of the long words is {line['width']} wide, but its glyphs "
                   f"add up to {width}")
            expect(line["width"] <= 800, f"line {index} of the long words is {line['width']} wide")
            broken += 1 if line["hyphen"] else 0
        expect((broken > 5) == with_table, f"{broken} lines end inside a word, {'with' if with_table else 'without'} "
               "a table")

    # The same words in one of the chapter's languages: the tool breaks them
    # where that is the table's language, whichever tag names it.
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
    """Reads a book through a glyph store with `bn-pages glyphs --store`, twice, and checks the store's file with a
    second reader of its layout: every glyph that the tool reports as new to the book is in the store under its key,
    with eight bytes of metrics and a picture of the size reported, and the store holds nothing else. Then reads the
    book in a second fonts image through the same store, and checks that each image finds its own glyphs; that the
    tool fails, and leaves the file alone, when a stored glyph's metrics differ from the image's although its record
    is whole; and that it refuses a file that is not a store, and a store of another format. Returns how many
    glyphs the first image's reading stored."""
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
    # The bytes that the tool reports writing: a header for each group, and a record and a slot for each glyph.
    wrote = opened * 16 + sum(19 + len(value) + 8 for _, _, value in held)
    writes = opened + sum(1 + (19 + len(value) + 255) // 256 for _, _, value in held)
    expect(f"store: wrote {wrote} bytes in {writes} writes; " in lines[2],
           f"the tool reported {lines[2]!r}, and the store's file holds {wrote} written bytes")

    # Read again, the book finds every glyph, and the store's file is unchanged.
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

    # Keep the same roles, styles and sizes but change the regular serif font.
    # Both images should then hit their own glyphs on the same flash.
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

    # Swap the dimensions without changing the picture length, or alter a side
    # movement. Recompute the CRC so the trial itself must catch the mismatch.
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

    # Neither unrelated data nor a store with another version may be reclaimed.
    old = bytearray(before)
    old[group * read.group_bytes + 4] = 1
    old[group * read.group_bytes + 12] = 254
    for contents in (b"X" * read.group_bytes, old):
        store.write_bytes(contents)
        refused = run(*arguments)
        expect(refused.returncode == 1 and b"not a recognized glyph store" in refused.stderr
               and store.read_bytes() == contents, f"unrecognized store: {refused.returncode} {refused.stderr!r}")

    # A store too small for a group.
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
        # chapter that has not been imported, whose body class is known only
        # where its imported chapters have the text that settles it.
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
                # Its cells, if any, record where their rows and tables begin, as the importer would write them.
                described.write_bytes(to_text(segment_tool.with_starts(chapter)))
                wrote = run(bundle_tool, "write-chapter", bundle, number, described)
                expect(wrote.returncode == 0, f"write-chapter {number} exited with {wrote.returncode}: "
                       f"{wrote.stderr.decode()!r}")
            # How much text settles the body class of a book with a chapter
            # that has not been imported is the test's own choice: one
            # character more than the book has imported, which leaves the class
            # unknown, and then exactly as much, which settles it. A book with
            # every chapter imported has its class whatever is asked for.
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
                # The test's own limits, and none at size 20.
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
                    # The pages of two chapters; the third's lines are enough.
                    if number != 2:
                        checked += pages_tool.check_pages(tool, bundle, number, chapters[number],
                                                          pages_tool.units_of(lines, blocks), blocks, geometry, PAGE[1],
                                                          number, 2)
                # The faces that a walk of the chapter of many faces reports
                # the text was laid out in.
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
                # With the body class known, the second chapter's first block
                # is in nine faces, which is one more than there are numbers.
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

        # A size equally near two steps rounds to the smaller, and the tool
        # reports a file that is not an image.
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
