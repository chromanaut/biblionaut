"""Reads style sheets and `style` attributes a second way, and finds the kind of
face that a font-family value names.

Python has no CSS parser, so this module has one. It shares no code with
CssReader and uses another method: it reads the whole sheet at once and removes
the comments first, where CssReader reads a byte at a time. Both follow the
description in docs/css.md of what CssReader reads and skips, so a comparison
finds mistakes in following that description.

`class_of_families` finds the kind of face. It uses the known face names that
the tool prints (`known_families`), which the unit tests check. Unlike the
firmware, it finds all the words of a name at once, and chooses the best match
at the end.

The module holds text as a str with one character for each byte (latin-1), so
lengths are in bytes.
"""

from __future__ import annotations

import re
import subprocess
import zlib
from fractions import Fraction

from support import expect

SPACE = " \t\n\r\f"
MAX_PRELUDE = 1024
MAX_DECLARATION = 512
MAX_COMPOUNDS = 8
MAX_CLASSES = 12
MAX_ATTRIBUTES = 8
MAX_NUMBER = 100_000_000
MOST_DROPPED_TEXT = 80


def lower(text: str) -> str:
    """Returns `text` with A to Z in lowercase and every other character
    unchanged."""
    return "".join(chr(ord(ch) + 32) if "A" <= ch <= "Z" else ch for ch in text)


def is_name_char(ch: str) -> bool:
    return ch.isascii() and (ch.isalnum() or ch in "-_") or ord(ch) >= 0x80


def number_text(thousandths: int) -> str:
    size = abs(thousandths)
    text = ("-" if thousandths < 0 else "") + str(size // 1000)
    if size % 1000:
        text += (".%03d" % (size % 1000)).rstrip("0")
    return text


EVERYWHERE = {"inherit": "inherit", "unset": "inherit", "initial": "initial"}
FONT_STYLES = {"normal": "normal", "italic": "italic", "oblique": "oblique"}
FONT_WEIGHTS = {"normal": "normal", "bold": "bold", "bolder": "bolder", "lighter": "lighter"}
FONT_VARIANTS = {"normal": "normal", "small-caps": "small-caps"}
# The keywords of font-variant-numeric, each with its kind. A value may not have
# two keywords of one kind.
NUMERIC = {"lining-nums": "figure", "oldstyle-nums": "figure", "proportional-nums": "spacing",
           "tabular-nums": "spacing", "diagonal-fractions": "fraction", "stacked-fractions": "fraction",
           "ordinal": "ordinal", "slashed-zero": "zero"}
FONT_SIZES = {name: name for name in ("xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large",
                                      "smaller", "larger")}
NORMAL = {"normal": "normal"}
AUTO = {"auto": "auto"}
TEXT_ALIGNS = {name: name for name in ("left", "right", "center", "justify", "start", "end")}
DECORATIONS = {name: name for name in ("none", "underline", "line-through", "overline")}
VERTICAL_ALIGNS = {name: name for name in ("baseline", "sub", "super", "top", "bottom", "middle", "text-top",
                                           "text-bottom")}
DISPLAYS = {name: name for name in ("block", "inline", "inline-block", "list-item", "none")}
FLOATS = {name: name for name in ("left", "right", "none")}
BREAKS_AROUND = {"auto": "auto", "always": "always", "avoid": "avoid", "page": "always", "left": "always",
                 "right": "always", "recto": "always", "verso": "always", "avoid-page": "avoid"}
BREAKS_INSIDE = {"auto": "auto", "avoid": "avoid", "avoid-page": "avoid"}
LIST_STYLE_TYPES = {"none": "none", "disc": "disc", "circle": "circle", "square": "square", "decimal": "decimal",
                    "decimal-leading-zero": "decimal-leading-zero", "lower-alpha": "lower-alpha",
                    "lower-latin": "lower-alpha", "upper-alpha": "upper-alpha", "upper-latin": "upper-alpha",
                    "lower-roman": "lower-roman", "upper-roman": "upper-roman"}
BORDER_STYLES = {name: name for name in ("none", "hidden", "solid", "dotted", "dashed", "double", "groove", "ridge",
                                         "inset", "outset")}
# CSS Backgrounds and Borders defines the named widths as 1, 3, and 5 pixels.
BORDER_WIDTHS = {"thin": 1000, "medium": 3000, "thick": 5000}
# The possible colors in `border`: a hexadecimal color, a color function, or a
# name. This module does not check the name.
COLOUR = re.compile(r"#(?:[0-9a-f]{3}|[0-9a-f]{4}|[0-9a-f]{6}|[0-9a-f]{8})|(?:rgba?|hsla?)\(.*\)|[a-z]+",
                    re.IGNORECASE | re.DOTALL | re.ASCII)

# Each unit, with the unit that replaces it, and how many of that unit equal one
# of it, as a fraction.
UNITS = {"px": ("px", 1, 1), "em": ("em", 1, 1), "rem": ("rem", 1, 1), "%": ("%", 1, 1), "pt": ("px", 4, 3),
         "pc": ("px", 16, 1), "in": ("px", 96, 1), "cm": ("px", 9600, 254), "mm": ("px", 960, 254),
         "q": ("px", 240, 254), "ex": ("em", 1, 2), "ch": ("em", 1, 2)}


def opacity(text: str) -> str | None:
    """Returns an opacity as the tool writes it: 0 for a number or a percentage
    that is not above zero, and 1 for any other. Returns None if `text` is
    neither. An exponent does not change whether a number is zero."""
    match = re.fullmatch(r"([+-]?)([0-9]+|[0-9]*\.[0-9]+)([eE][+-]?[0-9]+)?%?", text)
    if not match:
        return None
    return "0" if match.group(1) == "-" or Fraction(match.group(2)) == 0 else "1"


def length(text: str, *, negative: bool = False, number: bool = False, percent: bool = True) -> str | None:
    """Returns a length as the tool writes it, or None if `text` is not a length
    that the property allows."""
    at = 0
    below = False
    if at < len(text) and text[at] in "+-":
        below = text[at] == "-"
        at += 1
    whole = 0
    thousandths = 0
    digits = False
    while at < len(text) and text[at] in "0123456789":
        whole = min(whole * 10 + int(text[at]), MAX_NUMBER)
        digits = True
        at += 1
    if at < len(text) and text[at] == ".":
        at += 1
        scale = 100
        fraction = False
        while at < len(text) and text[at] in "0123456789":
            thousandths += scale * int(text[at])
            scale //= 10
            fraction = True
            at += 1
        if not fraction:
            return None
        digits = True
    if not digits:
        return None
    unit = text[at:]
    if len(unit) > 1 and unit[0] in "eE" and unit[1] in "0123456789+-":
        return None
    value = whole * 1000 + thousandths
    if not unit:
        if value != 0 and not number:
            return None
        kept = "" if number else "px"
    else:
        known = UNITS.get(lower(unit))
        if known is None or (known[0] == "%" and not percent):
            return None
        kept, times, over = known
        value = (min(value, MAX_NUMBER) * times + over // 2) // over
    value = min(value, MAX_NUMBER)
    if below:
        if not negative and value != 0:
            return None
        value = -value
    return number_text(value) + kept


def next_piece(rest: str) -> tuple[str, str]:
    """Returns the next piece of a value, and the text after it."""
    rest = rest.strip(SPACE)
    at = 0
    depth = 0
    quote = ""
    while at < len(rest):
        ch = rest[at]
        if quote:
            if ch == "\\" and at + 1 < len(rest):
                at += 1
            elif ch == quote:
                quote = ""
        elif ch in "\"'":
            quote = ch
        elif ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1 if depth else 0
        elif depth == 0 and ch in SPACE:
            break
        at += 1
    return rest[:at], rest[at:]


def family_list(text: str, most: int) -> list[str]:
    """Returns the names of a font-family value, each cut to `most` bytes."""
    names = []
    rest = text
    while rest:
        name = ""
        quote = ""
        space = False
        at = 0
        while at < len(rest):
            ch = rest[at]
            if quote:
                if ch == quote:
                    quote = ""
                    at += 1
                    continue
                if ch == "\\" and at + 1 < len(rest):
                    at += 1
            elif ch in "\"'":
                quote = ch
                at += 1
                continue
            elif ch == ",":
                break
            if rest[at] in SPACE:
                space = bool(name)
            else:
                if space:
                    name += " "
                    space = False
                name += lower(rest[at])
            at += 1
        rest = rest[at + 1:]
        if name:
            names.append(name[:most])
    return names


def families(text: str) -> str:
    """Returns the names of a font-family value, as the tool writes them."""
    return ", ".join(family_list(text, 256))


# The values of `content` for a `::before` or an `::after`, and of `quotes`.
CONTENTS = {word: word for word in ("none", "normal", "open-quote", "close-quote", "no-open-quote",
                                    "no-close-quote")}
QUOTES = {"none": "none", "auto": "auto"}
WHITE_SPACES = {word: word for word in ("normal", "nowrap", "pre", "pre-wrap", "pre-line", "break-spaces")}
POSITIONS = {word: word for word in ("static", "relative", "absolute", "fixed", "sticky")}
# The values of `text-transform`. CssReader does not read the values that change
# the width of characters.
TRANSFORMS = {word: word for word in ("none", "capitalize", "uppercase", "lowercase")}
VISIBILITIES = {word: word for word in ("visible", "hidden", "collapse")}
FAMILY_KEYWORDS = {"serif": "serif", "ui-serif": "serif", "math": "serif", "sans-serif": "sans", "system-ui": "sans",
                   "ui-sans-serif": "sans", "monospace": "mono", "ui-monospace": "mono", "cursive": "script",
                   "fantasy": "other"}
MOST_FAMILY_NAME = 128
MOST_FAMILY_LETTERS = 64
MOST_FAMILY_WORDS = 16


def known_families(tool: str) -> list[tuple[str, str, bool]]:
    """Returns the known face names, each with its kind of face and whether it
    matches only a whole word."""
    result = subprocess.run([tool, "family", "--names"], capture_output=True, check=False)
    expect(result.returncode == 0, f"bn-css family --names exited with {result.returncode}: {result.stderr!r}")
    known = []
    for line in result.stdout.decode("latin-1").splitlines():
        parts = line.split(" ")
        expect(len(parts) in (2, 3) and parts[0] in ("serif", "sans", "mono", "script", "other", "nothing") and
               (len(parts) == 2 or parts[2] == "word") and parts[1].isascii() and parts[1].isalpha() and
               parts[1].islower(), f"bn-css family --names prints an unexpected line {line!r}")
        known.append((parts[1], parts[0], len(parts) == 3))
    expect(len(known) > 100 and [name for name, _, _ in known] == sorted({name for name, _, _ in known}),
           f"bn-css family --names prints {len(known)} names, or repeats a name, or prints them out of order")
    return known


def class_of_family(name: str, known: list[tuple[str, str, bool]]) -> tuple[str | None, str]:
    """Returns the kind of face of one name, and how the function found it
    (`keyword` or `name`), or (None, `-`) if it found none."""
    if name in FAMILY_KEYWORDS:
        return FAMILY_KEYWORDS[name], "keyword"
    # The words of the name are its runs of Latin letters. `letters` keeps the
    # first MOST_FAMILY_LETTERS letters of all the words together, and `words`
    # keeps the position of each of the first MOST_FAMILY_WORDS words in it. A
    # word that extends past the last letter is cut there.
    found = re.findall(r"[a-z]+", lower(name))
    letters = "".join(found)[:MOST_FAMILY_LETTERS]
    words = []
    start = 0
    for word in found:
        if start >= MOST_FAMILY_LETTERS or len(words) == MOST_FAMILY_WORDS:
            break
        words.append((start, letters[start:start + len(word)]))
        start += len(word)
    def places_of(known_name: str) -> list[int]:
        return [at for at in range(len(letters)) if letters.startswith(known_name, at)]

    # A known name of kind `nothing` says nothing about the kind of face. It
    # never matches, and hides any match inside it.
    nothings = [(at, at + len(known_name)) for known_name, kind, _ in known if kind == "nothing"
                for at in places_of(known_name)]
    candidates = []
    for known_name, kind, whole_word in known:
        if kind == "nothing":
            continue
        places = [at for at, word in words if word == known_name] if whole_word else places_of(known_name)
        places = [at for at in places
                  if not any(start <= at and at + len(known_name) <= end for start, end in nothings)]
        if places:
            candidates.append((len(known_name), max(places), kind))
    if not candidates:
        return None, "-"
    return max(candidates)[2], "name"  # The longest match, and the last of several equally long.


def class_of_families(text: str, known: list[tuple[str, str, bool]]) -> tuple[str, str]:
    """Returns the kind of face of a font-family value, and how the function
    found it."""
    for name in family_list(text, MOST_FAMILY_NAME):
        kind, how = class_of_family(name, known)
        if kind is not None:
            return kind, how
    return "other", "-"


def is_weight(text: str) -> str | None:
    value = length(text, number=True, percent=False)
    if value is None or not value.isdigit() or not 1 <= int(value) <= 1000:
        return None
    return value


def declare(text: str, out: list[str], known: list | None = None, faces: list[str] | None = None) -> None:
    """Appends to `out` what one declaration sets, or why it was dropped.

    It reports a list of font families by its names. With the known face names
    (`known`), it reports the kind of face of the list, as the cascade does. It
    appends each list that it reads to `faces`, as written.
    """
    text = text.strip(SPACE)
    if not text:
        return
    colon = text.find(":")
    name = (text if colon < 0 else text[:colon]).strip(SPACE)
    if colon < 0 or not name or not all(is_name_char(ch) for ch in name):
        out.append("X declaration: " + text[:MOST_DROPPED_TEXT])
        return
    value = text[colon + 1:].strip(SPACE)
    important = ""
    trimmed = value
    if len(trimmed) >= 10 and lower(trimmed[-9:]) == "important":
        before = trimmed[:-9].strip(SPACE)
        if before.endswith("!"):
            value = before[:-1].strip(SPACE)
            important = " !important"
    prop = lower(name)
    told: list[str] = []

    def say(which: str, what: str) -> None:
        told.append(f"D {which}: {what}{important}")

    def family_value(written: str) -> str:
        if faces is not None:
            faces.append(written)
        return families(written) if known is None else class_of_families(written, known)[0]

    def words(which: str, table: dict[str, str], extra=None) -> bool:
        what = EVERYWHERE.get(lower(value)) or table.get(lower(value)) or (extra(value) if extra else None)
        if what is None:
            return False
        say(which, what)
        return True

    def sides(first: str, table: dict[str, str], negative: bool) -> bool:
        values = []
        rest = value
        while True:
            piece, rest = next_piece(rest)
            if not piece:
                break
            if len(values) == 4:
                return False
            everywhere = EVERYWHERE.get(lower(piece))
            if everywhere and (values or rest.strip(SPACE)):
                return False
            what = everywhere or table.get(lower(piece)) or length(piece, negative=negative)
            if what is None:
                return False
            values.append(what)
        if not values:
            return False
        which = [[0, 0, 0, 0], [0, 1, 0, 1], [0, 1, 2, 1], [0, 1, 2, 3]][len(values) - 1]
        for side, index in zip(("top", "right", "bottom", "left"), which):
            say(f"{first}-{side}", values[index])
        return True

    def font() -> bool:
        everywhere = EVERYWHERE.get(lower(value))
        names = ("font-style", "font-variant", "font-variant-numeric", "font-weight", "font-size", "line-height",
                 "font-family")
        if everywhere:
            for which in names:
                say(which, everywhere)
            return True
        style = variant = weight = height = "normal"
        piece, rest = next_piece(value)
        for _ in range(4):
            if not piece:
                break
            small = lower(piece)
            if small == "normal":
                pass
            elif small in FONT_STYLES:
                style = small
            elif small in FONT_VARIANTS:
                variant = small
            elif small in FONT_WEIGHTS:
                weight = small
            elif is_weight(piece):
                weight = is_weight(piece)
            else:
                break
            piece, rest = next_piece(rest)
        slash = piece.find("/")
        size_text = piece if slash < 0 else piece[:slash]
        size = FONT_SIZES.get(lower(size_text)) or length(size_text)
        if size is None:
            return False
        # CSS allows spaces on either side of the slash.
        if slash < 0 and rest.strip(SPACE).startswith("/"):
            piece, rest = next_piece(rest)
            slash = 0
        if slash >= 0:
            height_text = piece[slash + 1:]
            if not height_text:
                height_text, rest = next_piece(rest)
            height = NORMAL.get(lower(height_text)) or length(height_text, number=True)
            if height is None:
                return False
        family = rest.strip(SPACE)
        if not family:
            return False
        for which, what in zip(names, (style, variant, "normal", weight, size, height, family_value(family))):
            say(which, what)
        return True

    def decoration() -> bool:
        what = EVERYWHERE.get(lower(value))
        rest = value
        while what is None:
            piece, rest = next_piece(rest)
            if not piece:
                return False
            what = DECORATIONS.get(lower(piece))
        say("text-decoration", what)
        return True

    def list_style() -> bool:
        # The marker's type, position, and image, in any order. CssReader
        # reports only the type.
        what = EVERYWHERE.get(lower(value))
        if what is not None:
            say("list-style-type", what)
            return True
        kinds = []
        nones = 0
        rest = value
        while True:
            piece, rest = next_piece(rest)
            if not piece:
                break
            low = lower(piece)
            if low == "none":
                nones += 1
            elif low in LIST_STYLE_TYPES:
                kinds.append(LIST_STYLE_TYPES[low])
            elif low not in ("inside", "outside") and not (len(piece) > 4 and low.startswith("url(") and
                                                           piece.endswith(")")):
                return False
        if len(kinds) > 1 or (not kinds and not nones and not value.strip(SPACE)):
            return False
        say("list-style-type", kinds[0] if kinds else "none" if nones else "disc")
        return True

    def border_width(piece: str) -> str | None:
        named = BORDER_WIDTHS.get(lower(piece))
        return number_text(named) + "px" if named is not None else length(piece, percent=False)

    def border(which: tuple[str, ...]) -> bool:
        # A width, a line style, and a color, in any order, each at most once.
        # CssReader does not report the color. Without a style, the border has
        # none. Without a width, it has a medium width.
        everywhere = EVERYWHERE.get(lower(value))
        line, width = "none", number_text(BORDER_WIDTHS["medium"]) + "px"
        if everywhere:
            line = width = everywhere
        else:
            found: dict[str, str] = {}
            pieces = []
            rest = value
            while True:
                piece, rest = next_piece(rest)
                if not piece:
                    break
                pieces.append(piece)
            if not pieces:
                return False
            for piece in pieces:
                kind = ("line" if lower(piece) in BORDER_STYLES else
                        "width" if border_width(piece) is not None else
                        "colour" if lower(piece) not in EVERYWHERE and COLOUR.fullmatch(piece) else None)
                if kind is None or kind in found:
                    return False
                found[kind] = piece
            line = lower(found.get("line", line))
            width = border_width(found["width"]) if "width" in found else width
        for side in which:
            say(f"border-{side}-style", line)
        for side in which:
            say(f"border-{side}-width", width)
        return True

    def border_sides(kind: str) -> bool:
        # One to four values, assigned to the sides as in `margin`. The top gets
        # the first value. The bottom gets the third, or the first if there are
        # fewer than three.
        told_values = []
        rest = value
        while True:
            piece, rest = next_piece(rest)
            if not piece:
                break
            everywhere = EVERYWHERE.get(lower(piece))
            if len(told_values) == 4 or (everywhere and (told_values or rest.strip(SPACE))):
                return False
            what = everywhere or (BORDER_STYLES.get(lower(piece)) if kind == "style" else border_width(piece))
            if what is None:
                return False
            told_values.append(what)
        if not told_values:
            return False
        say(f"border-top-{kind}", told_values[0])
        say(f"border-bottom-{kind}", told_values[2 if len(told_values) >= 3 else 0])
        return True

    any_length = lambda v: length(v, negative=True)  # noqa: E731
    not_below = lambda v: length(v)  # noqa: E731
    understood = None
    if prop == "font-style":
        understood = words("font-style", FONT_STYLES)
    elif prop == "font-weight":
        understood = words("font-weight", FONT_WEIGHTS, is_weight)
    elif prop == "font-variant":
        # CSS specifies that this property also sets font-variant-numeric to
        # normal.
        understood = words("font-variant", FONT_VARIANTS)
        if understood:
            say("font-variant-numeric", EVERYWHERE.get(lower(value), "normal"))
    elif prop == "font-variant-numeric":
        written = [lower(word) for word in re.split(f"[{SPACE}]+", value.strip(SPACE)) if word]
        kinds = [NUMERIC.get(word) for word in written]
        if lower(value.strip(SPACE)) in EVERYWHERE or written == ["normal"]:
            understood = words("font-variant-numeric", {"normal": "normal"})
        elif written and None not in kinds and len(set(kinds)) == len(kinds):
            say("font-variant-numeric", "oldstyle-nums" if "oldstyle-nums" in written else "normal")
            understood = True
        else:
            understood = False
    elif prop == "font-family":
        understood = bool(value) and words("font-family", {}, family_value)
    elif prop == "font-size":
        understood = words("font-size", FONT_SIZES, not_below)
    elif prop == "font":
        understood = font()
    elif prop == "line-height":
        understood = words("line-height", NORMAL, lambda v: length(v, number=True))
    elif prop == "text-align":
        understood = words("text-align", TEXT_ALIGNS)
    elif prop == "text-indent":
        understood = words("text-indent", {}, any_length)
    elif prop in ("text-decoration", "text-decoration-line"):
        understood = decoration()
    elif prop == "vertical-align":
        understood = words("vertical-align", VERTICAL_ALIGNS, any_length)
    elif prop == "margin":
        understood = sides("margin", AUTO, True)
    elif prop in ("margin-top", "margin-right", "margin-bottom", "margin-left"):
        understood = words(prop, AUTO, any_length)
    elif prop == "padding":
        understood = sides("padding", {}, False)
    elif prop in ("padding-top", "padding-right", "padding-bottom", "padding-left"):
        understood = words(prop, {}, not_below)
    elif prop == "display":
        understood = words("display", DISPLAYS)
    elif prop == "float":
        understood = words("float", FLOATS)
    elif prop in ("page-break-before", "break-before"):
        understood = words("break-before", BREAKS_AROUND)
    elif prop in ("page-break-after", "break-after"):
        understood = words("break-after", BREAKS_AROUND)
    elif prop in ("page-break-inside", "break-inside"):
        understood = words("break-inside", BREAKS_INSIDE)
    elif prop in ("width", "height"):
        understood = words(prop, AUTO, not_below)
    elif prop == "list-style-type":
        understood = words("list-style-type", LIST_STYLE_TYPES)
    elif prop == "list-style":
        understood = list_style()
    elif prop == "border":
        understood = border(("top", "bottom"))
    elif prop in ("border-top", "border-bottom"):
        understood = border((prop[7:],))
    elif prop == "border-style":
        understood = border_sides("style")
    elif prop == "border-width":
        understood = border_sides("width")
    elif prop in ("border-top-style", "border-bottom-style"):
        understood = words(prop, BORDER_STYLES)
    elif prop in ("border-top-width", "border-bottom-width"):
        understood = words(prop, {}, border_width)
    elif prop == "quotes":
        # CssReader does not read the marks that a book lists.
        understood = words("quotes", QUOTES)
    elif prop == "white-space":
        understood = words("white-space", WHITE_SPACES)
    elif prop == "position":
        understood = words("position", POSITIONS)
    elif prop in ("top", "bottom", "left"):
        understood = words(prop, AUTO, any_length)
    elif prop == "text-transform":
        understood = words("text-transform", TRANSFORMS)
    elif prop == "letter-spacing":
        understood = words("letter-spacing", {"normal": "normal"}, lambda v: length(v, negative=True, percent=False))
    elif prop == "visibility":
        understood = words("visibility", VISIBILITIES)
    elif prop == "opacity":
        understood = words("opacity", {}, opacity)
    elif prop == "content":
        # An empty string generates nothing, as `none` does. CssReader does not
        # read any other string.
        if value in ('""', "''"):
            say("content", "none")
            understood = True
        else:
            understood = words("content", CONTENTS)
    if understood is None:
        out.append("X property: " + name[:MOST_DROPPED_TEXT])
    elif not understood:
        out.append("X value: " + text[:MOST_DROPPED_TEXT])
    else:
        out.extend(told)


COMMENT = "\0"  # Replaces a comment. No attribute of a document can hold this byte.


def without_comments(source: str) -> str:
    """Returns the text of a `style` attribute with COMMENT in place of each
    comment. A comment cannot begin inside quotes or directly after a backslash.
    A comment that is not closed extends to the end."""
    out = ""
    at = 0
    quote = ""
    literal = -1  # The position after a backslash.
    while at < len(source):
        ch = source[at]
        if not quote and at != literal and source.startswith("/*", at):
            close = source.find("*/", at + 2)
            at = close + 2 if close >= 0 else len(source)
            out += COMMENT
            continue
        out += ch
        at += 1
        if quote and ch == "\\":
            out += source[at:at + 1]
            at += 1
        elif quote:
            quote = "" if ch == quote else quote
        elif ch in "\"'":
            quote = ch
        elif ch == "\\" and at - 1 != literal:
            literal = at
    return out


def read_style(text: bytes, known: list | None = None) -> list[bytes]:
    """Returns the lines that `bn-css style` prints for a `style` attribute.
    With `known`, it reports a list of families as its kind of face."""
    out: list[str] = []
    source = without_comments(text.decode("latin-1"))

    def end_declaration(piece: str) -> None:
        # Only a declaration with a comment inside it has a length limit,
        # because CssReader must join its parts.
        whole = piece.replace(COMMENT, "")
        if whole != piece and len(whole) > MAX_DECLARATION:
            out.append("X too long: " + whole[:MAX_DECLARATION].strip(SPACE)[:MOST_DROPPED_TEXT])
        else:
            declare(whole, out, known)

    start = 0
    depth = 0
    quote = ""
    at = 0
    while at <= len(source):
        ch = source[at] if at < len(source) else ";"
        if at < len(source) and quote:
            if ch == "\\":
                at += 1
            elif ch == quote:
                quote = ""
        elif at < len(source) and ch in "\"'":
            quote = ch
        elif at < len(source) and ch == "(":
            depth += 1
        elif at < len(source) and ch == ")":
            depth -= 1 if depth else 0
        elif ch == ";" and (depth == 0 or at >= len(source)):
            end_declaration(source[start:min(at, len(source))])
            start = at + 1
        at += 1
    return [line.translate(ESCAPES).encode("latin-1") for line in out]


def take_escape(text: list[str], at: int, out: int) -> tuple[int, int]:
    """Decodes the escape whose backslash is just before `at`, and writes the
    result at `out`. Returns both new positions."""
    if text[at] not in "0123456789abcdefABCDEF":
        text[out] = text[at]
        return at + 1, out + 1
    digits = ""
    while len(digits) < 6 and at < len(text) and text[at] in "0123456789abcdefABCDEF":
        digits += text[at]
        at += 1
    if at < len(text) and text[at] in SPACE:
        at += 1
    code = int(digits, 16)
    if code == 0 or code > 0x10FFFF or 0xD800 <= code <= 0xDFFF:
        code = 0xFFFD if at - out >= 3 else ord("?")
    for byte in chr(code).encode("utf-8"):
        text[out] = chr(byte)
        out += 1
    return at, out


def take_name(text: list[str], at: int) -> tuple[str, int]:
    """Returns the name at `at` and its end. Decodes the name's escapes in
    place."""
    start = at
    out = at
    first = at
    if first < len(text) and text[first] == "-":
        first += 1
    if first >= len(text) or text[first] in "0123456789" or not (is_name_char(text[first]) or text[first] == "\\"):
        return "", at
    while at < len(text):
        ch = text[at]
        if is_name_char(ch):
            text[out] = ch
            out += 1
            at += 1
        elif ch == "\\" and at + 1 < len(text) and text[at + 1] != "\n":
            at, out = take_escape(text, at + 1, out)
        else:
            break
    return "".join(text[start:out]), at


def take_string(text: list[str], at: int) -> tuple[str | None, int]:
    """Returns the string whose opening quote is at `at`, without its quotes and
    backslashes, and its end. Returns None for a string that is not closed."""
    quote = text[at]
    at += 1
    start = out = at
    while at < len(text):
        ch = text[at]
        if ch == quote:
            return "".join(text[start:out]), at + 1
        if ch == "\n":
            return None, at
        if ch != "\\":
            text[out] = ch
            out += 1
            at += 1
        elif at + 1 >= len(text):
            return None, at
        elif text[at + 1] == "\n":
            at += 2
        else:
            at, out = take_escape(text, at + 1, out)
    return None, at


ASKINGS = {"~": "~=", "|": "|=", "^": "^=", "$": "$=", "*": "*="}


def take_attribute(text: list[str], at: int) -> tuple[str | None, int, tuple | None]:
    """Reads the attribute test in the brackets that open at `at`. Returns the
    test as the tool writes it, or None if it is not valid, the end of the
    brackets, and the test as (name, sign, value, any prefix, any case)."""

    def spaces(at: int) -> int:
        while at < len(text) and text[at] in SPACE:
            at += 1
        return at

    def follows(at: int, mark: str) -> bool:
        return at + 1 < len(text) and text[at] == mark

    at = spaces(at + 1)
    any_prefix = False
    may_have_prefix = True
    if follows(at, "*") and text[at + 1] == "|":
        any_prefix = True
        may_have_prefix = False
        at += 2
    elif follows(at, "|") and text[at + 1] != "=":
        may_have_prefix = False
        at += 1
    name_start = at
    name, at = take_name(text, at)
    if not name:
        return None, at, None
    if may_have_prefix and follows(at, "|") and text[at + 1] != "=":
        local, at = take_name(text, at + 1)
        if not local:
            return None, at, None
        name += ":" + local

    def named() -> str:
        # Writes the lowercase name back into `text`, as CssReader does, after
        # the rest of the test proves valid. The tool reports a dropped test as
        # the book wrote it.
        text[name_start:name_start + len(name)] = list(lower(name))
        return "[" + ("*|" if any_prefix else "") + lower(name)

    at = spaces(at)
    if at < len(text) and text[at] == "]":
        return named() + "]", at + 1, (lower(name), "", "", any_prefix, False)
    if at < len(text) and text[at] == "=":
        asking = "="
        at += 1
    elif at + 1 < len(text) and text[at] in ASKINGS and text[at + 1] == "=":
        asking = ASKINGS[text[at]]
        at += 2
    else:
        return None, at, None
    at = spaces(at)
    if at < len(text) and text[at] in "\"'":
        value, at = take_string(text, at)
        if value is None:
            return None, at, None
    else:
        value, at = take_name(text, at)
        if not value:
            return None, at, None
    any_case = False
    at = spaces(at)
    if at < len(text) and text[at] != "]":
        flag, at = take_name(text, at)
        if lower(flag) not in ("i", "s"):
            return None, at, None
        any_case = lower(flag) == "i"
        at = spaces(at)
    if at >= len(text) or text[at] != "]":
        return None, at, None
    return (named() + asking + '"' + value + '"' + (" i" if any_case else "") + "]", at + 1,
            (lower(name), asking, value, any_prefix, any_case))


def skip_brackets(text: list[str], at: int) -> int:
    depth = 0
    quote = ""
    while at < len(text):
        ch = text[at]
        if quote:
            if ch == "\\":
                at += 1
            elif ch == quote:
                quote = ""
        elif ch in "\"'":
            quote = ch
        elif ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1
            if depth == 0:
                return at + 1
        at += 1
    return at


def read_selector(piece: str, out: list[str], shapes: list | None = None) -> bool:
    """Appends to `out` the line of one selector, or why it was dropped. Returns
    False if it was dropped.

    If `shapes` is given, the function also appends to it what the selector
    matches: its parts from the outermost, its pseudo-element ("",
    "first-letter", "before", or "after"), and its rank. Each part is (its
    combinator with the previous part, element, id, classes, attribute tests,
    whether it must be the first child of its parent).
    """
    text = list(piece.strip(SPACE))

    def drop(kind: str, what: str | None = None) -> bool:
        out.append(f"X {kind}: " + ("".join(text) if what is None else what)[:MOST_DROPPED_TEXT])
        return False

    parts: list[str] = []
    asked: list[tuple] = []
    class_total = 0
    attribute_total = 0
    ids = classes = elements = 0
    pseudo = ""
    combinator = ""
    want_part = True
    at = 0
    while at < len(text):
        space = False
        while at < len(text) and text[at] in SPACE:
            at += 1
            space = True
        if at >= len(text):
            break
        ch = text[at]
        if ch == "~":
            return drop("sibling selector")
        if ch in ">+":
            if want_part:
                return drop("selector")
            combinator = f" {ch} "
            want_part = True
            at += 1
            continue
        if not want_part:
            if not space:
                return drop("selector")
            combinator = " "
        if pseudo or len(parts) == MAX_COMPOUNDS:
            return drop("selector")
        element = ""
        part_id = ""
        part_classes: list[str] = []
        part_attributes: list[str] = []
        part_asked: list[tuple] = []
        anything = False
        link = False
        first_child = False
        if ch == "*":
            anything = True
            at += 1
        elif ch not in ".#:[":
            start = at
            element, at = take_name(text, at)
            if not element:
                return drop("selector")
            element = lower(element)
            text[start:start + len(element)] = list(element)
            elements += 1
            anything = True
        if at < len(text) and text[at] == "|":
            return drop("selector")
        while at < len(text) and text[at] not in SPACE and text[at] not in ">+~":
            mark = text[at]
            if pseudo:
                return drop("selector")
            if mark == "[":
                if attribute_total == MAX_ATTRIBUTES:
                    return drop("selector")
                shown_attribute, at, record = take_attribute(text, at)
                if shown_attribute is None:
                    return drop("attribute selector")
                part_attributes.append(shown_attribute)
                part_asked.append(record)
                attribute_total += 1
                classes += 1
                anything = True
                continue
            if mark in ".#":
                at += 1
                name, at = take_name(text, at)
                if not name or (mark == "#" and part_id) or (mark == "." and class_total == MAX_CLASSES):
                    return drop("selector")
                if mark == "#":
                    part_id = name
                    ids += 1
                else:
                    part_classes.append(name)
                    class_total += 1
                    classes += 1
                anything = True
                continue
            if mark != ":":
                return drop("selector")
            colon = at
            at += 1
            is_element = False
            if at < len(text) and text[at] == ":":
                is_element = True
                at += 1
            name_start = at
            name, at = take_name(text, at)
            if not name:
                return drop("selector")
            name = lower(name)
            text[name_start:name_start + len(name)] = list(name)
            bracketed = at < len(text) and text[at] == "("
            if bracketed:
                at = skip_brackets(text, at)
            is_element = is_element or name in ("first-letter", "first-line", "before", "after")
            if is_element and name in ("first-letter", "before", "after"):
                pseudo = name
                elements += 1
            elif not is_element and name == "link":
                # CssReader reads `:link` as `[href]`.
                if not link:
                    if attribute_total == MAX_ATTRIBUTES:
                        return drop("selector")
                    part_attributes.append("[href]")
                    part_asked.append(("href", "", "", False, False))
                    attribute_total += 1
                    link = True
                classes += 1
            elif text[colon:colon + 2] != [":", ":"] and name == "first-child" and not bracketed:
                first_child = True
                classes += 1
            else:
                return drop("pseudo-element" if is_element else "pseudo-class",
                            "".join(text[colon:name_start + len(name)]))
            anything = True
        if not anything:
            return drop("selector")
        shown = (element + ("#" + part_id if part_id else "") + "".join("." + name for name in part_classes) +
                 "".join(part_attributes) + (":first-child" if first_child else ""))
        parts.append(combinator + (shown or "*"))
        asked.append((combinator.strip(" ") or (" " if combinator else ""), element, part_id, part_classes, part_asked,
                      first_child))
        want_part = False
    if not parts or want_part:
        return drop("selector")
    out.append(f"S {min(ids, 255)},{min(classes, 255)},{min(elements, 255)} " + "".join(parts) +
               (" ::" + pseudo if pseudo else ""))
    if shapes is not None:
        shapes.append({"parts": asked, "pseudo": pseudo,
                       "rank": (min(ids, 255), min(classes, 255), min(elements, 255))})
    return True


def selector_end(text: str) -> int:
    depth = 0
    quote = ""
    at = 0
    while at < len(text):
        ch = text[at]
        if quote:
            if ch == "\\":
                at += 1
            elif ch == quote:
                quote = ""
        elif ch in "\"'":
            quote = ch
        elif ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1 if depth else 0
        elif ch == "," and depth == 0:
            return at
        at += 1
    return len(text)


def media_applies(query: str) -> bool:
    query = query.strip(SPACE)
    if not query:
        return True
    for one in query.split(","):
        one = one.strip(SPACE)
        if not one or "(" in one:
            continue
        turned = False
        word, rest = next_piece(one)
        if lower(word) == "not":
            turned = True
            word, rest = next_piece(rest)
        elif lower(word) == "only":
            word, rest = next_piece(rest)
        if not word or rest.strip(SPACE):
            continue
        if (lower(word) in ("all", "screen")) != turned:
            return True
    return False


def take_url(text: str) -> tuple[str, str]:
    text = text.strip(SPACE)
    if lower(text[:4]) == "url(":
        close = text.find(")")
        if close < 0:
            return "", ""
        inside = text[4:close].strip(SPACE)
        if len(inside) >= 2 and inside[0] in "\"'" and inside[-1] == inside[0]:
            inside = inside[1:-1]
        return inside, text[close + 1:]
    if text[:1] in ("\"", "'"):
        close = text.find(text[0], 1)
        if close < 0:
            return "", ""
        return text[1:close], text[close + 1:]
    return "", ""


def unwrapped(text: str) -> str:
    text = text.strip(SPACE)
    for wrapper in ("\xef\xbb\xbf", "<!--", "-->"):
        if text.startswith(wrapper):
            text = text[len(wrapper):].strip(SPACE)
    return text


ESCAPES = str.maketrans({"\\": "\\\\", "\n": "\\n", "\t": "\\t", "\r": "\\r"})


def read_css(data: bytes, rules: list | None = None, known: list | None = None,
             faces: list[str] | None = None) -> list[bytes]:
    """Returns the lines that `bn-css rules` prints for a sheet.

    If `rules` is given, the function also appends each reported rule to it: its
    selectors as read_selector() records them, and its declarations as
    (property, value, whether important), with the value as printed.
    """
    source = data.decode("latin-1")
    # The sheet without its comments. Each character has a flag that is True if
    # the character is literal: inside quotes, or after a backslash.
    plain: list[tuple[str, bool]] = []
    quote = ""
    escaped = False
    at = 0
    while at < len(source):
        ch = source[at]
        if not quote and not escaped and ch == "/" and at + 1 < len(source) and source[at + 1] == "*":
            close = source.find("*/", at + 2)
            at = len(source) if close < 0 else close + 2
            continue
        at += 1
        if quote or escaped:
            plain.append((ch, True))
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch in (quote, "\n"):
                quote = ""
            continue
        if ch in "\"'":
            quote = ch
        elif ch == "\\":
            escaped = True
        plain.append((ch, False))

    out: list[str] = []
    at = 0
    end = len(plain)

    def skip_block() -> None:
        nonlocal at
        depth = 1
        while at < end:
            ch, itself = plain[at]
            at += 1
            if not itself and ch == "{":
                depth += 1
            elif not itself and ch == "}":
                depth -= 1
                if depth == 0:
                    return

    def read_block() -> None:
        """Reads the declarations of a rule, up to its closing brace."""
        nonlocal at
        text: list[str] = []
        too_long = False
        parens = braces = 0

        def end_declaration() -> None:
            nonlocal text, too_long, parens, braces
            what = "".join(text).strip(SPACE)
            if too_long:
                out.append("X too long: " + what[:MOST_DROPPED_TEXT])
            else:
                declare(what, out, known, faces)
            text = []
            too_long = False
            parens = braces = 0

        while at < end:
            ch, itself = plain[at]
            at += 1
            if not itself:
                if ch == "{":
                    braces += 1
                elif ch == "}":
                    if braces == 0:
                        break
                    braces -= 1
                elif ch in "([":
                    parens += 1
                elif ch in ")]" and parens > 0:
                    parens -= 1
                elif ch == ";" and parens == 0 and braces == 0:
                    end_declaration()
                    continue
            if len(text) < MAX_DECLARATION:
                text.append(ch)
            else:
                too_long = True
        end_declaration()
        out.append("}")

    while at < end:
        # Reads the text before a block, or an at-rule up to its semicolon.
        text: list[str] = []
        too_long = False
        parens = 0
        block = None
        while at < end:
            ch, itself = plain[at]
            at += 1
            if not itself:
                if not text and ch in SPACE:
                    continue
                if ch == "{":
                    block = True
                    break
                if ch in "([":
                    parens += 1
                elif ch in ")]" and parens > 0:
                    parens -= 1
                elif parens == 0:
                    if ch == ";" and unwrapped("".join(text)).startswith("@"):
                        block = False
                        break
                    if ch == "}":
                        text = []
                        too_long = False
                        parens = 0
                        continue
            if len(text) < MAX_PRELUDE:
                text.append(ch)
            else:
                too_long = True
        prelude = unwrapped("".join(text))
        if block is None:
            # The sheet ended. An at-rule that extends to the end of the sheet
            # is complete.
            if not prelude.startswith("@"):
                break
            block = False
        if too_long:
            out.append("X too long: " + prelude[:MOST_DROPPED_TEXT])
            if block:
                skip_block()
            continue
        if prelude.startswith("@"):
            letters = list(prelude)
            name, after = take_name(letters, 1)
            name = lower(name)
            rest = prelude[after:].strip(SPACE)
            if name == "media" and block:
                if not media_applies(rest):
                    out.append("X media block: " + rest[:MOST_DROPPED_TEXT])
                    skip_block()
                continue
            if name == "import" and not block:
                url, media = take_url(rest)
                if url and media_applies(media):
                    out.append("I " + url)
                    continue
            out.append("X at-rule: " + name[:MOST_DROPPED_TEXT])
            if block:
                skip_block()
            continue
        if not block:
            continue
        selectors: list[str] = []
        shapes: list[dict] = []
        rest = prelude
        while rest:
            cut = selector_end(rest)
            read_selector(rest[:cut], selectors, shapes)
            rest = rest[cut + 1:]
        told = any(line.startswith("S ") for line in selectors)
        opened = False
        for line in selectors:
            if line.startswith("S ") and not opened:
                out.append("{")
                opened = True
            out.append(line)
        if not told:
            out.append("X rule: ")
            skip_block()
            continue
        first = len(out)
        read_block()
        if rules is not None:
            sets = []
            for line in out[first:]:
                if line.startswith("D "):
                    name, _, value = line[2:].partition(": ")
                    important = value.endswith(" !important")
                    sets.append((name, value[:-len(" !important")] if important else value, important))
            rules.append({"selectors": shapes, "declarations": sets})
    return [line.translate(ESCAPES).encode("latin-1") for line in out]


def checksum(lines: list[bytes]) -> int:
    crc = 0
    for line in lines:
        crc = zlib.crc32(line + b"\n", crc)
    return crc
