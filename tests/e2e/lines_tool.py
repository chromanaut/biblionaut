#!/usr/bin/env python3
"""End-to-end test of bn-lines, and so of the paragraph setter.

The test compares bn-lines with a second implementation in Python, which shares
no code with it, on random paragraphs with random hyphenation patterns. The
second implementation splits a whole paragraph at once into the stretches inside
which no line can end, and the places between them. It then tries every pair of
places as the two ends of a line, to find the lowest possible cost: the sum of
the squares of the gaps and the penalties for hyphens.

The lines of bn-lines must have exactly that cost. Each line must be a run of
whole stretches, and its width, its spaces, and its flags must match its text.
If the lines are too narrow for a word or the setter has little memory, the cost
may be higher, but the lines must still hold the paragraph's text.

usage: lines_tool.py BN_LINES BN_HYPHEN WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from support import Failure, expect, run  # noqa: E402

SOFT_HYPHEN = "­"
ZERO_WIDTH_SPACE = "​"
DASHES = "-‐‒–—"
JOINERS = "⁠﻿"  # The word joiner and U+FEFF. No line ends between a dash and one of them.
# Characters that end a sentence or close a bracket or a quotation. No line ends
# between a dash and one of them.
CLOSING = ".,;:!?)]}>\"'’”»"
LONGEST_WORD = 63  # In characters. The hyphenator does not break a longer word.

# The letters of the random languages, and characters that are not letters of
# any.
LETTERS = "abcdefg"
OTHERS = "x0123456789'é ‑"


# ---- The made-up face, as bn-lines defines it ----


def character_width(character: str, style: int) -> int:
    first = character.encode()[0]
    if first in (0xCC, 0xCD):
        return 0
    if character in "iljtf.,;:'!|":
        width = 18
    elif character in "mwMW":
        width = 54
    elif "A" <= character <= "Z":
        width = 44
    elif character == "-":
        width = 22
    elif first >= 0xC0:
        width = 40
    else:
        width = 36
    return width + 4 * style


def space_width(style: int) -> int:
    return 18 + 4 * style


def hyphen_width(style: int) -> int:
    return 22 + 4 * style


# ---- The language ----


class Language:
    """Random patterns, as the test passes them to bn-hyphen and as the second
    implementation stores them."""

    def __init__(self, rng: random.Random):
        self.left = rng.randint(1, 3)
        self.right = rng.randint(1, 3)
        self.written: list[str] = []
        self.patterns: dict[str, list[int]] = {}
        for _ in range(60):
            letters = "".join(rng.choice(LETTERS) for _ in range(rng.randint(1, 4)))
            if rng.randrange(8) == 0:
                letters = "." + letters
            numbers = [rng.randrange(1, 6) if rng.randrange(3) == 0 else 0 for _ in range(len(letters) + 1)]
            if letters.startswith("."):
                numbers[0] = 0
            self.written.append(
                "".join((str(n) if n else "") + letter for n, letter in zip(numbers, letters))
                + (str(numbers[-1]) if numbers[-1] else "")
            )
            before = self.patterns.get(letters, [0] * len(numbers))
            self.patterns[letters] = [max(a, b) for a, b in zip(before, numbers)]
        # The letters are those in the patterns, and the capitals of those from
        # a to z.
        self.letters = {letter for text in self.patterns for letter in text} - {"."}

    def is_letter(self, character: str) -> bool:
        return character.lower() in self.letters and len(character.lower()) == 1 and character.isascii()

    def places_in(self, stretch: str) -> set[int]:
        """Returns the places where a run of letters may be broken, as the
        number of letters before each."""
        marked = "." + stretch.lower() + "."
        levels = [0] * (len(marked) + 1)
        for at in range(len(marked)):
            for length in range(1, len(marked) - at + 1):
                numbers = self.patterns.get(marked[at : at + length])
                if numbers:
                    for place, number in enumerate(numbers):
                        levels[at + place] = max(levels[at + place], number)
        return {
            before
            for before in range(self.left, len(stretch) - self.right + 1)
            if levels[before + 1] % 2 == 1
        }

    def places_in_word(self, word: str) -> set[int]:
        """Returns the places where a word may be broken, as the number of
        characters before each."""
        if len(word) > LONGEST_WORD:
            return set()
        places: set[int] = set()
        start = 0
        while start < len(word):
            if not self.is_letter(word[start]):
                start += 1
                continue
            end = start
            while end < len(word) and self.is_letter(word[end]):
                end += 1
            places |= {start + before for before in self.places_in(word[start:end])}
            start = end
        return places


# ---- A paragraph divided into stretches ----

SPACE, HYPHEN, FREE, LINE_END = "space", "hyphen", "free", "line end"


class Stretch:
    """Text inside which no line ends: its position in the paragraph's bytes, and its width."""

    def __init__(self, begin: int):
        self.begin = begin
        self.end = begin
        self.width = 0


class Place:
    """A place between two stretches where a line may end."""

    def __init__(self, kind: str, width: int = 0, extra: int = 0):
        self.kind = kind
        self.width = width  # The width of a space, if no line ends at it.
        self.extra = extra  # The width of the hyphen shown, if a line ends at it.


def take_apart(written: str, language: Language | None) -> tuple[str, list]:
    """Returns the text of a paragraph, and its stretches with the places
    between them. `written` is the paragraph as it is in the file."""
    # The asterisks are not text. Each one turns the second style on or off.
    characters: list[tuple[str, int, int]] = []  # Each character, its style, and its offset in bytes.
    style = 0
    offset = 0
    for character in written:
        if character == "*":
            style = 1 - style
            continue
        characters.append((character, style, offset))
        offset += len(character.encode())
    text = "".join(character for character, _, _ in characters)

    parts: list = []  # Stretches and places, in order.

    def place(new: Place) -> None:
        """Adds a line end, or adds another place if a stretch comes before it
        on the same line of the text."""
        if not parts or (isinstance(parts[-1], Place) and parts[-1].kind == LINE_END):
            if new.kind == LINE_END:
                parts.append(new)
            return  # No stretch has come since the start of the paragraph or the last line end.
        if isinstance(parts[-1], Place):
            before = parts[-1]
            if new.kind == SPACE and before.kind == SPACE:
                before.width = min(before.width + new.width, 0xFFFF)  # Consecutive spaces are one place.
            elif new.kind in (SPACE, LINE_END):
                parts[-1] = new  # A line end, or a space after a word, replaces the previous place.
            return  # A second place directly after one inside a word has no effect.
        parts.append(new)

    at = 0
    while at < len(characters):
        character, style, _ = characters[at]
        if character == "\n":
            place(Place(LINE_END))
            at += 1
            continue
        if character in " \t\r":
            place(Place(SPACE, width=space_width(style)))
            at += 1
            continue
        end = at
        while end < len(characters) and characters[end][0] not in " \t\r\n":
            end += 1
        word = characters[at:end]
        letters = "".join(character for character, _, _ in word)
        breaks = set()
        if language is not None and SOFT_HYPHEN not in letters:
            breaks = language.places_in_word(letters)

        stretch: Stretch | None = None
        letter_seen = False
        for index, (character, style, begins) in enumerate(word):
            if index in breaks and stretch is not None:
                place(Place(HYPHEN, extra=hyphen_width(word[index - 1][1])))
                stretch = None
            if character == SOFT_HYPHEN:
                # A soft hyphen has no width, and no line shows it. It has no
                # effect before the first stretch of its word.
                if stretch is not None:
                    place(Place(HYPHEN, extra=hyphen_width(word[index - 1][1])))
                stretch = None
                continue
            if character == ZERO_WIDTH_SPACE:
                if stretch is not None:
                    place(Place(FREE))
                stretch = None
                continue
            if stretch is None:
                stretch = Stretch(begins)
                parts.append(stretch)
            stretch.width += character_width(character, style)
            stretch.end = begins + len(character.encode())
            if character in DASHES:
                following = word[index + 1][0] if index + 1 < len(word) else ""
                minus_before_figure = character == "-" and following.isdigit() and following.isascii()
                joined = following != "" and following in JOINERS
                closing = following != "" and following in CLOSING
                if (letter_seen and following and following not in DASHES and not minus_before_figure and not joined
                        and not closing):
                    place(Place(FREE))
                    stretch = None
            else:
                letter_seen = True
        at = end

    # A place at the end of the paragraph has no effect.
    while parts and isinstance(parts[-1], Place):
        parts.pop()
    return text, parts


def cheapest(parts: list, widths: list[int], rest: int, penalty: int) -> int | None:
    """Returns the lowest cost of the lines, or None if some line cannot fit."""
    if not parts:
        return 0
    first = len(widths)

    def allowed(line: int) -> int:
        return widths[line] if line < first else rest

    widest = max(widths + [rest])
    # before[i] is the width of everything before part i if no line ends before
    # it: the stretches, and the spaces between them.
    before = [0]
    for part in parts:
        before.append(before[-1] + part.width)

    # A line can end at each place, and at the end of the paragraph.
    ends = [index for index, part in enumerate(parts) if isinstance(part, Place)] + [len(parts)]
    # The lowest cost so far, by the part at which a line begins and the number
    # of lines before it, which is capped at `first`.
    best: dict[tuple[int, int], int] = {(0, 0): 0}
    for end in ends:
        last = end == len(parts) or parts[end].kind == LINE_END
        extra = parts[end].extra if end < len(parts) else 0
        found: dict[int, int] = {}
        too_far_back = []
        for (begin, lines), cost in best.items():
            inside = before[end] - before[begin]
            if inside > widest:
                too_far_back.append((begin, lines))  # The line would be wider still at every later place.
                continue
            width = inside + extra
            if width > allowed(lines):
                continue
            gap = allowed(lines) - width
            total = cost + (0 if last else gap * gap)
            if end < len(parts) and parts[end].kind == HYPHEN:
                total += penalty
            after = min(lines + 1, first)
            if after not in found or total < found[after]:
                found[after] = total
        for key in too_far_back:
            del best[key]
        if last:
            best = {}  # No line continues past a line end in the text.
        for lines, cost in found.items():
            best[(end + 1, lines)] = cost
        if not best:
            return None
    return min(best.values())


# ---- The output of bn-lines ----


class Line:
    def __init__(self, printed: str):
        fields = printed.split("\t")
        expect(len(fields) == 6, f"bn-lines printed a line without six fields: {printed!r}")
        self.begin, self.end, self.width, self.spaces = (int(field) for field in fields[:4])
        self.flags = "" if fields[4] == "-" else fields[4]
        self.text = fields[5]


def lines_of(tool: Path, file: Path, options: list) -> list[list[Line]]:
    done = run(tool, file, *options)
    expect(done.returncode == 0, f"bn-lines failed on {file.name}: {done.stderr.decode(errors='replace')}")
    paragraphs: list[list[Line]] = [[]]
    for printed in done.stdout.decode().split("\n")[:-1]:
        if printed == "":
            paragraphs.append([])
        else:
            paragraphs[-1].append(Line(printed))
    expect(paragraphs[-1] == [], "bn-lines did not end a paragraph with an empty line")
    return paragraphs[:-1]


def styles_of(written: str) -> list[int]:
    """Returns the style of each byte of a paragraph's text."""
    styles: list[int] = []
    style = 0
    for character in written:
        if character == "*":
            style = 1 - style
        else:
            styles += [style] * len(character.encode())
    return styles


def added_up(text: bytes, styles: list[int], begin: int, end: int, hyphen: bool) -> tuple[int, int, int]:
    """Returns a line's width, its number of spaces, and its number of
    characters, computed only from its bytes."""
    on = text[begin:end].decode()
    width = spaces = characters = 0
    offset = begin
    last_style = 0
    in_space = False
    for character in on:
        style = styles[offset]
        offset += len(character.encode())
        if character in " \t\r":
            width += space_width(style)
            spaces += 0 if in_space else 1
            in_space = True
            continue
        if character in (SOFT_HYPHEN, ZERO_WIDTH_SPACE):
            continue  # It has no width, and spaces on both sides of it are consecutive.
        in_space = False
        width += character_width(character, style)
        characters += 1
        last_style = style
    return width + (hyphen_width(last_style) if hyphen else 0), spaces, characters


def check_paragraph(what: str, written: str, lines: list[Line], language: Language | None, widths: list[int],
                    rest: int, penalty: int, fits: bool) -> None:
    text, parts = take_apart(written, language)
    data = text.encode()
    styles = styles_of(written)
    stretches = [part for part in parts if isinstance(part, Stretch)]

    # Every line must be text of the paragraph, and its figures must match that
    # text.
    for number, line in enumerate(lines):
        expect(0 <= line.begin <= line.end <= len(data), f"{what}: line {number} is not in the text")
        shown = data[line.begin : line.end].decode() + ("-" if "h" in line.flags else "")
        expect(line.text == shown, f"{what}: line {number} is printed as {line.text!r}, and its bytes are {shown!r}")
        width, spaces, characters = added_up(data, styles, line.begin, line.end, "h" in line.flags)
        expect(line.width == width,
               f"{what}: line {number} is reported as {line.width} wide, but its characters add up to {width}")
        expect(line.spaces == spaces,
               f"{what}: line {number} is reported to have {line.spaces} spaces, but has {spaces}")
        allowed = widths[number] if number < len(widths) else rest
        expect(("w" in line.flags) == (line.width > allowed), f"{what}: line {number} has the wrong too-wide flag")
        expect("w" not in line.flags or characters <= 1,
               f"{what}: line {number} is too wide with {characters} characters on it")

    # The lines together must hold every stretch once, in order.
    held = b"".join(data[line.begin : line.end] for line in lines)
    wanted = b"".join(data[stretch.begin : stretch.end] for stretch in stretches)

    def bare(some: bytes) -> bytes:
        for nothing in (" ", "\t", "\r", SOFT_HYPHEN, ZERO_WIDTH_SPACE):
            some = some.replace(nothing.encode(), b"")
        return some

    expect(bare(held) == bare(wanted),
           f"{what}: the lines do not contain the paragraph's words, each once and in order")
    if not fits:
        return

    # Each line must be a run of whole stretches that ends at a place, and the
    # lines must have the lowest possible cost.
    begins = {stretch.begin: index for index, stretch in enumerate(parts) if isinstance(stretch, Stretch)}
    ends = {stretch.end: index for index, stretch in enumerate(parts) if isinstance(stretch, Stretch)}
    cost = 0
    expected_begin = 0
    for number, line in enumerate(lines):
        expect(line.begin in begins and line.end in ends, f"{what}: line {number} begins or ends inside a stretch")
        begin, end = begins[line.begin], ends[line.end] + 1
        expect(begin == expected_begin, f"{what}: line {number} does not begin where the line before ended")
        ended_at = parts[end] if end < len(parts) else None
        last = ended_at is None or ended_at.kind == LINE_END
        expect(("l" in line.flags) == last, f"{what}: line {number} has the wrong last-line flag")
        expect(("h" in line.flags) == (ended_at is not None and ended_at.kind == HYPHEN),
               f"{what}: line {number} has the wrong hyphen flag")
        allowed = widths[number] if number < len(widths) else rest
        if not last:
            cost += (allowed - line.width) ** 2
        if ended_at is not None and ended_at.kind == HYPHEN:
            cost += penalty
        expected_begin = end + 1
    expect(expected_begin == len(parts) + 1 or not parts, f"{what}: the lines stop before the paragraph does")
    least = cheapest(parts, widths, rest, penalty)
    expect(least is not None, f"{what}: the second computation finds no way to break the lines")
    expect(cost == least, f"{what}: the lines cost {cost}, but the cheapest breaks cost {least}")


# ---- Random paragraphs ----


def made_up_word(rng: random.Random, most: int) -> str:
    word = ""
    for _ in range(rng.randint(1, most)):
        chance = rng.randrange(45)
        if chance >= 44:
            word += rng.choice(JOINERS)
        elif chance >= 42:
            word += rng.choice(DASHES) + rng.choice(JOINERS)
        elif chance >= 40:
            # Leaves out the period, which can make a word a domain name. The
            # setter would then break the word as an address, which this
            # implementation does not support.
            word += rng.choice(DASHES) + rng.choice(CLOSING.replace(".", ""))
        elif chance < 30:
            letter = rng.choice(LETTERS)
            word += letter.upper() if rng.randrange(12) == 0 else letter
        elif chance < 34:
            word += rng.choice(OTHERS)
        elif chance < 36:
            word += rng.choice(DASHES)
        elif chance < 37:
            word += "--"
        elif chance < 38:
            word += SOFT_HYPHEN
        elif chance < 39:
            word += ZERO_WIDTH_SPACE
        else:
            word += "*"
    return word


def made_up_paragraph(rng: random.Random, longest_word: int) -> str:
    """Returns a paragraph as the file has it: lines of text, none of them empty."""

    def has_text(line: str) -> bool:
        """Returns whether a line has anything except asterisks, spaces, soft
        hyphens, and zero width spaces."""
        for nothing in ("*", " ", SOFT_HYPHEN, ZERO_WIDTH_SPACE):
            line = line.replace(nothing, "")
        return line != ""

    lines = [""]
    for _ in range(rng.randint(1, 70)):
        word = made_up_word(rng, longest_word)
        if rng.randrange(10) == 0:
            word = "*" + word + "*"
        lines[-1] += word
        chance = rng.randrange(20)
        if chance == 0 and has_text(lines[-1]):
            lines.append("")
        elif chance == 1:
            lines[-1] += "   "
        else:
            lines[-1] += " "
    # An empty line would end the paragraph, and any other line that has_text()
    # rejects would be a line end with no text before it.
    lines = [line for line in lines if has_text(line)]
    return "\n".join(lines) if lines else "a"


def check_made_up(tool: Path, hyphen_tool: Path, work: Path, seed: int) -> int:
    rng = random.Random(seed)
    language = Language(rng) if seed % 4 != 0 else None
    options: list = ["--nodes", 8192, "--records", 16384]
    if language is not None:
        patterns = work / f"patterns-{seed}.txt"
        table = work / f"table-{seed}.bnhy"
        patterns.write_text("\n".join(language.written) + "\n", encoding="utf-8")
        packed = run(hyphen_tool, "pack", patterns, "--out", table, "--language", "x-made-up", "--left",
                     language.left, "--right", language.right)
        expect(packed.returncode == 0, f"seed {seed}: bn-hyphen failed to pack the patterns: {packed.stderr.decode()}")
        options += ["--table", table]

    rest = rng.randint(1100, 2400)
    widths = [rng.randint(1000, rest) for _ in range(rng.randrange(4))] if seed % 3 == 0 else []
    penalty = rng.choice([0, 0, 400, 12100, 250000])
    options += ["--width", rest, "--penalty", penalty]
    if widths:
        options += ["--first", ",".join(str(width) for width in widths)]

    paragraphs = [made_up_paragraph(rng, 14) for _ in range(12)]
    file = work / f"text-{seed}.txt"
    file.write_text("\n\n".join(paragraphs) + "\n", encoding="utf-8")

    printed = lines_of(tool, file, options)
    expect(len(printed) == len(paragraphs),
           f"seed {seed}: bn-lines printed {len(printed)} paragraphs for {len(paragraphs)}")
    for number, (written, lines) in enumerate(zip(paragraphs, printed)):
        check_paragraph(f"seed {seed}, paragraph {number}", written, lines, language, widths, rest, penalty, True)

    # bn-lines --figures must count the same lines.
    figures = run(tool, file, *options, "--figures")
    expect(figures.returncode == 0, f"seed {seed}: bn-lines --figures failed")
    said = figures.stdout.decode()
    count = sum(len(lines) for lines in printed)
    hyphens = sum(1 for lines in printed for line in lines if "h" in line.flags)
    expect(f"paragraphs {len(paragraphs)}, " in said and f" lines {count}, " in said,
           f"seed {seed}: the figures do not count the paragraphs and lines: {said}")
    expect(f"lines with a hyphen shown {hyphens}, too wide 0\n" in said,
           f"seed {seed}: the figures do not count the hyphens: {said}")
    expect("lines settled early 0, in 0 paragraphs; lines cut short when the records ran out 0\n" in said,
           f"seed {seed}: bn-lines settled lines early though memory was left: {said}")

    # The same text on lines that are too narrow for some of its words, and with
    # little memory. The setter does not guarantee the lowest cost here.
    narrow = rng.randint(20, 400)
    cramped = ["--width", narrow, "--nodes", 32, "--records", 64, "--penalty", penalty]
    if language is not None:
        cramped += ["--table", work / f"table-{seed}.bnhy"]
    printed = lines_of(tool, file, cramped)
    expect(len(printed) == len(paragraphs),
           f"seed {seed} at {narrow}: bn-lines printed {len(printed)} paragraphs for {len(paragraphs)}")
    for number, (written, lines) in enumerate(zip(paragraphs, printed)):
        check_paragraph(f"seed {seed} at {narrow}, paragraph {number}", written, lines, language, [], narrow, penalty,
                        False)
    return count


def check_known(tool: Path, work: Path) -> None:
    """Checks paragraphs whose lines are known."""
    file = work / "known.txt"
    file.write_text(
        "aaaa bbb cc dddddddd ee\n\nopen-air aaaa mmm­iiii *wide*\nlast\n\nxxxx open-air\n", encoding="utf-8"
    )
    printed = lines_of(tool, file, ["--width", 350])
    shown = [[line.text for line in lines] for lines in printed]
    # If the setter filled each line before the next, the second line of the
    # first paragraph would be "cc" alone.
    expect(shown[0] == ["aaaa", "bbb cc", "dddddddd", "ee"], f"bn-lines set the known paragraph as {shown[0]}")
    # A line that ends at a soft hyphen shows a hyphen. The bytes of neither
    # line include the soft hyphen.
    expect(shown[1] == ["open-air", "aaaa mmm-", "iiii wide", "last"],
           f"bn-lines set the second known paragraph as {shown[1]}")
    second = printed[1]
    expect([line.flags for line in second] == ["", "h", "l", "l"], "the known lines have the wrong flags")
    expect((second[1].begin, second[1].end, second[2].begin) == (9, 17, 19), "the known lines have the wrong offsets")
    expect(second[1].width == 144 + 18 + 162 + 22, f"the line with a hyphen shown is {second[1].width} wide")
    # "iiii", a space, and "wide" in the second style, in which each character
    # is 4 wider.
    expect(second[2].width == 72 + 18 + (58 + 22 + 40 + 40), f"the styled line is {second[2].width} wide")
    expect(second[2].spaces == 1, "the styled line's space is not counted")
    # A line that ends after a hyphen in the text shows no added hyphen.
    expect(shown[2] == ["xxxx open-", "air"], f"bn-lines set the third known paragraph as {shown[2]}")
    expect([line.flags for line in printed[2]] == ["", "l"],
           "bn-lines flags a hyphen written in the text as an added one")


def check_refusals(tool: Path, work: Path) -> None:
    file = work / "known.txt"
    missing = run(tool, work / "no-such-file.txt")
    expect(missing.returncode == 1 and b"cannot read" in missing.stderr, "bn-lines did not reject a missing file")
    not_a_table = work / "not-a-table.bnhy"
    not_a_table.write_bytes(b"BNHY\x02 and then nothing a table has")
    refused = run(tool, file, "--table", not_a_table)
    expect(refused.returncode == 1 and b"bad table" in refused.stderr,
           "bn-lines did not reject a file that is not a table")
    older = work / "first-version.bnhy"
    older.write_bytes(b"BNHY\x01" + bytes(11))
    refused = run(tool, file, "--table", older)
    expect(refused.returncode == 1 and b"unsupported version" in refused.stderr,
           "bn-lines did not reject a table of another version as unsupported")
    no_width = run(tool, file, "--width", 0)
    expect(no_width.returncode == 1 and b"bad widths" in no_width.stderr, "bn-lines did not reject a width of 0")
    no_memory = run(tool, file, "--nodes", 8)
    expect(no_memory.returncode == 1 and b"no memory" in no_memory.stderr, "bn-lines did not reject too few nodes")
    unknown = run(tool, file, "--no-such-option")
    expect(unknown.returncode == 1 and b"usage:" in unknown.stderr, "bn-lines did not reject an unknown option")
    from_input = run(tool, "--width", 350, input="aaaa bbb cc dddddddd ee\n".encode())
    expect(from_input.returncode == 0 and from_input.stdout.count(b"\n") == 5,
           "bn-lines did not set the text from its standard input")


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    tool, hyphen_tool, work = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        check_known(tool, work)
        check_refusals(tool, work)
        lines = sum(check_made_up(tool, hyphen_tool, work, seed) for seed in range(1, 41))
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-lines agrees with the second computation: 480 paragraphs, {lines} lines at their full width")
    return 0


if __name__ == "__main__":
    sys.exit(main())
