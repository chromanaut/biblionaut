#!/usr/bin/env python3
"""End-to-end check of `bn-css cascade --styles`, and through it of element styles (epub/style_stack.h), run by CTest.

The unit tests state the computed style that an element should have for style sheets and documents written for them.
Here the test compares, line for line, what the tool reports for every element of a document with a second
implementation of the same thing: `styles_lines` below. It takes the declarations for each element from the Python
cascade (css_cascade_tool.py), which shares nothing with the tool; keeps the whole document as a tree; and computes
each element's style from its parent's by walking down the tree, with its own list of HTML's user-agent defaults.
The tool keeps no tree. Both were written from the same description of the rules, at the top of epub/style_stack.h,
so what each can catch in the other is a mistake in implementing that description.

They are compared on a style sheet and a document written here to exercise every rule, and on randomly generated
ones. tools/check-books.py compares them on real books.

usage: styles_tool.py BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import subprocess
import sys
import unicodedata
import xml.parsers.expat
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import css_cascade_tool  # noqa: E402
import css_tool  # noqa: E402
from css_tool import Failure, expect  # noqa: E402

LEVELS = 32          # How many open elements the tool keeps.
MAX_LANGUAGES = 15
MAX_LANGUAGE_BYTES = 23

# ---- HTML's user-agent defaults for its elements, as HTML's own rendering rules state them.

BLOCKS = set("""address article aside blockquote body caption center dd details dir div dl dt fieldset figcaption
figure footer form h1 h2 h3 h4 h5 h6 header hgroup hr html legend listing main menu nav ol optgroup option p
plaintext pre section summary table tbody td tfoot th thead tr ul xmp""".split())
NOTHING = set("""area base basefont col colgroup datalist head link math meta noembed noframes param rp rt script
source style template title track""".split())
NOT_SHOWN = {"math", "rt"}
QUOTES = {"open-quote", "close-quote", "no-open-quote", "no-close-quote"}
# What becomes of white space, for each value of `white-space` that keeps some of it.
WHITE_SPACES = {"pre": "as written", "pre-wrap": "as written", "break-spaces": "as written",
                "pre-line": "line ends"}
# The marks that open and close a quotation, and a quotation inside another, in each language whose marks differ from
# English's, as Unicode's CLDR 49 gives them (THIRD_PARTY.md), by the language's first subtag.
ENGLISH_MARKS = "\u201C\u201D\u2018\u2019"
QUOTE_MARKS = {"ady": "«»‘’", "agq": "„”‚’", "am": "«»‹›", "ar": "”“’‘", "ast": "«»“”", "bas": "«»„“", "be": "«»„“",
               "bg": "„“„“", "blo": "«»“”", "bm": "«»“”", "br": "«»“”", "bs": "„”‘’", "bua": "«»„“", "ca": "«»“”",
               "cs": "„“‚‘", "cv": "«»“”", "de": "„“‚‘", "dsb": "„“‚‘", "dua": "«»‘’", "dyo": "«»“”", "el": "«»“”",
               "eo": "“”«»", "et": "„“‚‘", "eu": "«»“”", "ewo": "«»“”", "fa": "«»‹›", "ff": "„”‚’", "fi": "””’’",
               "fr": "«»«»", "fur": "‘’“”", "gsw": "«»‹›", "he": "””’’", "hr": "„“‚‘", "hsb": "„“‚‘", "hu": "„”»«",
               "hy": "«»«»", "ia": "‘’“”", "ie": "«»“”", "is": "„“‚‘", "it": "«»“”", "ja": "「」『』", "jgo": "«»‹›",
               "ka": "„“«»", "kab": "«»“”", "kbd": "«»‘’", "kk": "«»“”", "kkj": "«»‹›", "ksf": "«»‘’", "ksh": "„“‚‘",
               "ky": "«»„“", "lag": "””’’", "lb": "„“‚‘", "lij": "«»“”", "lld": "”“’‘", "lt": "„“„“", "luy": "„“‚‘",
               "mg": "«»“”", "mk": "„“‚‘", "mua": "«»“”", "mzn": "«»‹›", "nb": "«»‘’", "nds": "„“‚‘", "nl": "‘’‘’",
               "nmg": "„”«»", "nn": "«»‘’", "nnh": "«»“”", "no": "«»‘’", "oc": "«»«»", "os": "«»„“", "pl": "„”«»",
               "pms": "«»“”", "prg": "„“„“", "rm": "«»‹›", "rn": "””’’", "ro": "„”«»", "ru": "«»„“", "rw": "«»‘’",
               "sah": "«»„“", "sc": "«»“”", "se": "””’’", "sg": "«»“”", "shi": "«»„”", "sk": "„“‚‘", "sl": "„“‚‘",
               "sn": "””’’", "sr": "„”’’", "st": "“’“”", "sv": "””’’", "syr": "”“’‘", "szl": "„”»«", "ti": "«»“”",
               "tk": "“”“”", "tn": "“”“”", "tyv": "«»„“", "ug": "»«›‹", "uk": "«»„“", "ur": "”“’‘", "uz": "“”’‘",
               "wae": "«»‹›", "yav": "«»«»", "yi": "””’’", "yue": "「」『』", "zgh": "«»„”"}
# Where a script or a region gives a language marks of its own, in CLDR 49: Chinese in its traditional script, named in
# the tag or likely in its region (likelySubtags); Portuguese in Portugal and in the regions whose parent is Portugal's
# (parentLocales); and French in Canada and in Switzerland.
TRADITIONAL_CHINESE = "「」『』"
TRADITIONAL_CHINESE_REGIONS = {"au", "bn", "gb", "gf", "hk", "id", "mo", "pa", "pf", "ph", "sr", "th", "tw", "us", "vn"}
PORTUGAL = "«»“”"
PORTUGAL_REGIONS = {"ao", "ch", "cv", "fr", "gq", "gw", "lu", "mo", "mz", "pt", "st", "tl"}
FRENCH_REGIONS = {"ca": "«»”“", "ch": "«»‹›"}
HEADINGS = {"h1": (2000, 670), "h2": (1500, 830), "h3": (1170, 1000), "h4": (1000, 1330), "h5": (830, 1670),
            "h6": (670, 2330)}
BOLD = {"b", "strong", "th"} | set(HEADINGS)
ITALIC = {"address", "cite", "dfn", "em", "i", "var"}
UNDERLINED = {"ins", "u"}
STRUCK = {"del", "s", "strike"}
VERBATIM = {"listing", "plaintext", "pre", "xmp"}
MONO = {"code", "kbd", "samp", "tt"} | VERBATIM
CENTRED = {"caption", "center", "th"}
ALIGN_IS_NOT_OF_LINES = {"caption", "hr", "table"}
BULLETED = {"dir", "menu", "ul"}
NUMBERED = {"ol"}
LISTS = BULLETED | NUMBERED | {"dl"}
MARGIN_EM = {"blockquote": 1000, "dl": 1000, "figure": 1000, "hr": 500, "p": 1000,
             **{name: 1000 for name in BULLETED | NUMBERED | VERBATIM}, **{h: m for h, (_, m) in HEADINGS.items()}}
SIDE_PX = {"blockquote": 40, "figure": 40}
PAGE = {"html", "body"}

NAMED_SIZES = {"xx-small": 563, "x-small": 625, "small": 813, "medium": 1000, "large": 1125, "x-large": 1500,
               "xx-large": 2000}
ALIGNS = ("left", "right", "center", "justify", "start", "end")
MARKERS = ("none", "disc", "circle", "square", "decimal", "decimal-leading-zero", "lower-alpha", "upper-alpha",
           "lower-roman", "upper-roman")
BITS = ("bold", "italic", "underline", "line-through", "small-caps", "raised", "lowered", "oldstyle-nums")
SIDES = ("top", "right", "bottom", "left")
LENGTH = re.compile(r"^(-?)(\d+)(?:\.(\d+))?(px|em|rem|%)?$")


# The most marks after a letter that are composed with it (epub::MarkComposer::kMostMarks).
MOST_MARKS = 30


def marks_of(tag: str) -> str:
    """The quotation marks for a language tag: open, close, inner open and inner close. The script is a subtag of four
    letters before the region, the region one of two letters, and a subtag of one character begins an extension."""
    subtags = re.split("[-_]", css_tool.lower(tag))
    first = subtags[0]
    if not re.fullmatch("[a-z]{2,3}", first):
        return ENGLISH_MARKS
    script = region = ""
    for subtag in subtags[1:]:
        if len(subtag) == 1:
            break
        if not script and re.fullmatch("[a-z]{4}", subtag):
            script = subtag
        elif re.fullmatch("[a-z]{2}", subtag):
            region = subtag
            break
    if first == "zh" and (script == "hant" if script else region in TRADITIONAL_CHINESE_REGIONS):
        return TRADITIONAL_CHINESE
    if first == "pt" and region in PORTUGAL_REGIONS:
        return PORTUGAL
    if first == "fr" and region in FRENCH_REGIONS:
        return FRENCH_REGIONS[region]
    return QUOTE_MARKS.get(first, ENGLISH_MARKS)


def composed_pair(first: str, second: str) -> str | None:
    """The character that two characters compose to, by Python's own Unicode data: the character whose canonical
    decomposition they are and which NFC makes of them, or None. The function does not look for Hangul syllables,
    for which Python's data gives no decomposition: the tests' documents have none."""
    made = unicodedata.normalize("NFC", first + second)
    if len(made) == 1 and unicodedata.decomposition(made).split() == [f"{ord(first):04X}", f"{ord(second):04X}"]:
        return made
    return None


def composed(text: str) -> str:
    """A run of text as importing composes it (epub/mark_composer.h), computed a second way. First, the marks after
    each letter are sorted by their combining classes, at most MOST_MARKS in a run, after which a character that
    composes with nothing cuts the run. Then each mark, and each starter that comes straight after the letter, is
    composed with the letter where Unicode composes the two and nothing between them blocks it, as UAX #15's sample
    code does. Unlike NFC, the function decomposes nothing first."""
    ordered: list[str | None] = []  # None is where a run of marks was cut.
    marks: list[str] = []
    for c in text:
        if unicodedata.combining(c) == 0:
            ordered += sorted(marks, key=unicodedata.combining) + [c]
            marks = []
            continue
        if len(marks) == MOST_MARKS:
            ordered += sorted(marks, key=unicodedata.combining) + [None]
            marks = []
        marks.append(c)
    ordered += sorted(marks, key=unicodedata.combining)
    out: list[str | None] = []
    starter = -1  # Where in `out` the letter is, if there is one.
    last = 0  # The class of the last character kept after it.
    for c in ordered:
        kind = 0 if c is None else unicodedata.combining(c)
        if starter >= 0 and out[starter] is not None and c is not None and (last < kind or last == 0):
            made = composed_pair(out[starter], c)
            if made is not None:
                out[starter] = made
                continue
        if kind == 0:
            starter = len(out)
        last = kind
        out.append(c)
    return "".join(c for c in out if c is not None)


def over(a: int, b: int) -> int:
    """a over b rounded to the nearest integer, with halves rounded away from zero."""
    return (a + b // 2) // b if a >= 0 else -((-a + b // 2) // b)


def as_size(size: int) -> int:
    return max(0, min(65535, size))


def as_part(part: int) -> int:
    return max(-32768, min(32767, part))


def amount(text: str):
    """A length as the tool prints one: (thousandths, unit), the unit `number` for none; None for a word."""
    match = LENGTH.match(text)
    if not match:
        return None
    thousandths = int(match.group(2)) * 1000 + int((match.group(3) or "").ljust(3, "0")[:3])
    return (-thousandths if match.group(1) else thousandths), match.group(4) or "number"


def as_length(text: str, size: int, root: int) -> tuple[int, int, int]:
    """(64ths of the reader's text size, 8ths of a pixel, 64ths of a percent of the page's width)."""
    number, unit = amount(text)
    if unit == "em":
        return as_part(over(number * size * 64, 1_000_000)), 0, 0
    if unit == "rem":
        return as_part(over(number * root * 64, 1_000_000)), 0, 0
    if unit == "%":
        return 0, 0, as_part(over(number * 64, 1000))
    return 0, as_part(over(number * 8, 1000)), 0


def part_text(value: int, of: int) -> str:
    size = abs(value)
    text = ("-" if value < 0 else "") + str(size // of)
    if size % of:
        text += (".%06d" % (size % of * 1_000_000 // of)).rstrip("0")
    return text


def length_text(length: tuple[int, int, int]) -> str:
    parts = [part_text(value, of) + unit for value, of, unit in zip(length, (64, 8, 64), ("em", "px", "%")) if value]
    return "+".join(parts) or "0"


def book(from_book: bool) -> str:
    return " book" if from_book else ""


class Text:
    """How text is styled."""

    def __init__(self, other: "Text | None" = None) -> None:
        self.bits = set(other.bits) if other else set()
        self.from_book = set(other.from_book) if other else set()
        self.family = other.family if other else "unset"
        self.family_from_book = other.family_from_book if other else False
        self.language = other.language if other else 0
        self.size = other.size if other else 1000
        self.size_from_book = other.size_from_book if other else False
        self.transform = other.transform if other else "none"
        self.letter_spacing = other.letter_spacing if other else 0  # In thousandths of the reader's text size.

    def set_bit(self, bit: str, on: bool, by_book: bool) -> None:
        (self.bits.add if on else self.bits.discard)(bit)
        (self.from_book.add if by_book else self.from_book.discard)(bit)

    def lines(self, mark: str, languages: list[str]) -> list[str]:
        out = []
        if self.size != 1000 or self.size_from_book:
            out.append(f"{mark} size: {self.size}{book(self.size_from_book)}")
        if self.bits:
            out.append(f"{mark} text: " + " ".join(bit for bit in BITS if bit in self.bits))
        if self.from_book:
            out.append(f"{mark} text-book: " + " ".join(bit for bit in BITS if bit in self.from_book))
        if self.family != "unset" or self.family_from_book:
            out.append(f"{mark} family: {self.family}{book(self.family_from_book)}")
        if self.language:
            out.append(f"{mark} language: {languages[self.language - 1]}")
        if self.transform != "none":
            out.append(f"{mark} transform: {self.transform}")
        if self.letter_spacing:
            out.append(f"{mark} letter-spacing: {self.letter_spacing}")
        return out


def set_text(said: dict[str, str], outside: Text, in_line: bool, root: int, text: Text) -> None:
    """Applies what a sheet declared about how text is styled to `text`; `outside` is what `inherit` takes."""
    transform = said.get("text-transform")
    if transform is not None:
        # `initial` and `none` leave the letters as the book writes them.
        text.transform = outside.transform if transform == "inherit" else (
            transform if transform in ("uppercase", "lowercase", "capitalize") else "none")
    size = said.get("font-size")
    if size is not None:
        found = amount(size)
        if found:
            number, unit = found
            text.size = as_size({"em": over(outside.size * number, 1000), "%": over(outside.size * number, 100_000),
                                 "rem": over(root * number, 1000)}.get(unit, over(number, 16)))
        elif size == "smaller":
            text.size = as_size(over(outside.size * 5, 6))
        elif size == "larger":
            text.size = as_size(over(outside.size * 6, 5))
        elif size == "inherit":
            text.size = outside.size
        else:
            text.size = NAMED_SIZES.get(size, 1000)
        text.size_from_book = True
    spacing = said.get("letter-spacing")
    if spacing is not None:
        # An em is of the element's own size, which is now known; a word is `inherit`, or one that adds nothing.
        found = amount(spacing)
        if found:
            number, unit = found
            text.letter_spacing = as_part(over(number * text.size, 1000) if unit == "em" else
                                          over(number * root, 1000) if unit == "rem" else over(number, 16))
        else:
            text.letter_spacing = outside.letter_spacing if spacing == "inherit" else 0
    weight = said.get("font-weight")
    if weight is not None:
        found = amount(weight)
        text.set_bit("bold", found[0] >= 600_000 if found else
                     "bold" in outside.bits if weight == "inherit" else weight in ("bold", "bolder"), True)
    slant = said.get("font-style")
    if slant is not None:
        text.set_bit("italic", "italic" in outside.bits if slant == "inherit" else slant in ("italic", "oblique"), True)
    variant = said.get("font-variant")
    if variant is not None:
        text.set_bit("small-caps", "small-caps" in outside.bits if variant == "inherit" else variant == "small-caps",
                     True)
    figures = said.get("font-variant-numeric")
    if figures is not None:
        text.set_bit("oldstyle-nums",
                     "oldstyle-nums" in outside.bits if figures == "inherit" else figures == "oldstyle-nums", True)
    if said.get("text-decoration") in ("underline", "line-through"):
        text.set_bit(said["text-decoration"], True, True)
    where = said.get("vertical-align")
    if in_line and where is not None:
        found = amount(where)
        if found:
            raised, lowered = found[0] > 0, found[0] < 0
        elif where == "inherit":
            raised, lowered = "raised" in outside.bits, "lowered" in outside.bits
        else:
            raised, lowered = where in ("super", "top", "text-top"), where in ("sub", "bottom", "text-bottom")
        text.set_bit("raised", raised, True)
        text.set_bit("lowered", lowered, True)
    # `position: relative` moves the text a step: `top` down, or where it is `auto`, `bottom` up. A percentage, and
    # `inherit` and `initial`, count as `auto`.
    up = 0
    if said.get("position") == "relative":
        for side, sign in (("top", -1), ("bottom", 1)):
            found = amount(said.get(side, "auto"))
            if found and found[1] != "%":
                up = sign * found[0]
                break
    if in_line and up != 0:
        toward, away = ("raised", "lowered") if up > 0 else ("lowered", "raised")
        if away in text.bits:
            text.set_bit(away, False, True)
        else:
            text.set_bit(toward, True, True)
    family = said.get("font-family")
    if family is not None:
        text.family = outside.family if family == "inherit" else "unset" if family == "initial" else family
        text.family_from_book = True


class Inside:
    """What an element passes on to the elements inside it."""

    def __init__(self) -> None:
        self.hidden = False
        self.text = Text()
        self.align = "unset"
        self.align_from_book = False
        self.indent = None  # A length, once a declaration has given one.
        self.indent_from_book = False
        self.line_height = None  # ("x", thousandths) or ("length", a length); None for the reader's.
        self.line_height_from_book = False
        self.marker = "disc"
        self.marker_from_book = False
        self.right_to_left = False
        self.white_space = "collapsed"  # Or "line ends" (`pre-line`), or "as written" (`pre`).
        self.spaces_as_written = False
        self.lists = 0
        self.in_list = False
        self.no_quotes = False


class Generated(str):
    """Text that an element generates before its content, or after it (`after`)."""

    after = False


class Element:
    def __init__(self, name: str, attributes: dict[str, str]) -> None:
        self.name = name
        self.attributes = attributes
        self.children: list[Element] = []
        # The elements and the pieces of text inside it, in their order; a reference to an entity is "&".
        self.content: list[Element | str] = []
        self.said: dict[str, str] = {}
        self.first_letter: dict[str, str] = {}
        # The `content` of the rules for its `::before` and its `::after`, by "before" and "after".
        self.generated: dict[str, str] = {}
        # Its computed style, by name, for the tests that build on it; "display" alone for display none.
        self.came: dict = {}
        # Where its opening tag and its closing tag began in the document, in bytes.
        self.at = self.end_at = 0


class Styles:
    """The computed style of every element of a document, as the lines that the tool prints."""

    def __init__(self, sheets: list[bytes], document: bytes, known: list, entity=None,
                 language: str | None = None, closed_at: int | None = None) -> None:
        # `entity` returns, from its name, the text for a reference to an entity that the document does not declare;
        # without it, every such reference is "&". Given the book's language, it puts the quotation marks that the
        # elements generate into their content, as the importer writes them (and as the tool does not). An element
        # whose end tag is at `closed_at` or after it generates nothing after its content: those are the end tags
        # that a test added to close a document that goes wrong there, which the importer never reaches.
        self.closed_at = closed_at
        # The declarations for each element, from the Python cascade, in the elements' order.
        cascade, _ = css_cascade_tool.cascade_lines(sheets, document, known)
        said: list[tuple[dict, dict, dict]] = []
        for line in cascade:
            text = line.decode("latin-1")
            if text.startswith("< "):
                said.append(({}, {}, {}))
            elif text[:2] in ("P ", "F "):
                name, _, value = text[2:].partition(": ")
                said[-1][text[0] == "F"][name] = value
            elif text[:2] in ("B ", "A "):
                said[-1][2]["before" if text[0] == "B" else "after"] = text[2:].partition(": ")[2]

        # The document, whole, as a tree.
        root: list[Element] = []
        open_elements: list[Element] = []
        count = 0

        def start(name: str, attributes: dict[str, str]) -> None:
            nonlocal count
            element = Element(name, attributes)
            element.said, element.first_letter, element.generated = said[count]
            element.at = parser.CurrentByteIndex
            count += 1
            (open_elements[-1].children if open_elements else root).append(element)
            if open_elements:
                open_elements[-1].content.append(element)
            open_elements.append(element)

        def end(_name: str) -> None:
            open_elements.pop().end_at = parser.CurrentByteIndex

        def text(piece: str) -> None:
            # Text that comes in several pieces between two tags is one run of text.
            if open_elements and piece:
                content = open_elements[-1].content
                if content and isinstance(content[-1], str):
                    content[-1] += piece
                else:
                    content.append(piece)

        def skipped(name: str, is_parameter: bool) -> None:
            if not is_parameter:
                text("&" if entity is None else entity(name))

        parser = xml.parsers.expat.ParserCreate()
        parser.StartElementHandler = start
        parser.EndElementHandler = end
        parser.CharacterDataHandler = text
        parser.SkippedEntityHandler = skipped
        parser.Parse(document, True)
        self.root = root

        # Each run of text between two tags composed, as importing composes it.
        def compose(element: Element) -> None:
            element.content = [composed(part) if isinstance(part, str) else part for part in element.content]
            for child in element.children:
                compose(child)
        for element in root:
            compose(element)

        self.elements = count
        self.lines: list[str] = []
        self.languages: list[str] = []
        self.root_size = 1000
        self.left_out = {"styles_too_deep": 0, "page_margins": 0, "inherits_of_own": 0, "languages_left_out": 0,
                         "breaks_avoided_before": 0, "not_shown": 0, "nowraps_wrapped": 0}
        for element in root:
            self.go(element, [], 0, False)
        if language is not None:
            self.quotes = 0
            for element in root:
                self.generate(element, language)

    def generate(self, element: Element, language: str) -> None:
        """Puts the marks that an element and everything inside it generate into their content, in the document's
        order, counting how deeply quotations are nested as it goes. A picture and a line end generate nothing."""
        came = element.came
        if came["display"] == "none":
            return
        name = css_tool.lower(element.name)
        generates = name not in ("br", "img") and name.rpartition(":")[2] != "image"
        if generates:
            mark = self.mark(came, came["before"], language)
            if mark:
                element.content.insert(0, Generated(mark))
        for child in element.children:
            self.generate(child, language)
        if generates and (self.closed_at is None or element.end_at < self.closed_at):
            mark = self.mark(came, came["after"], language)
            if mark:
                element.content.append(Generated(mark))
                element.content[-1].after = True

    def mark(self, came: dict, quote: str, language: str) -> str:
        """What a quote writes, as CSS counts quotes: an open quote shows the mark for the depth before it, and a close
        quote the mark for the depth after it, and none if no quotation is open."""
        opens = quote in ("open-quote", "no-open-quote")
        if quote == "none" or (not opens and self.quotes == 0):
            return ""
        self.quotes += 1 if opens else -1
        inner = self.quotes > (1 if opens else 0)
        if came["no_quotes"] or quote.startswith("no-"):
            return ""
        number = came["text"].language
        marks = marks_of(self.languages[number - 1] if number else language)
        return marks[(2 if inner else 0) + (0 if opens else 1)]

    def language(self, tag: str, outside: int) -> int:
        as_bytes = css_cascade_tool.bytes_as_text(tag)
        for number, known in enumerate(self.languages, 1):
            if css_tool.lower(known) == css_tool.lower(as_bytes):
                return number
        if len(self.languages) == MAX_LANGUAGES or len(as_bytes) > MAX_LANGUAGE_BYTES:
            self.left_out["languages_left_out"] += 1
            return outside
        self.languages.append(as_bytes)
        return len(self.languages)

    def go(self, element: Element, kept: list[Inside], depth: int, hidden: bool) -> None:
        """One element and everything inside it. `kept` holds what the elements that it is inside pass on, for the
        first LEVELS of them; `hidden` is whether any of them, at any depth, has display none."""
        self.lines.append("< " + css_cascade_tool.bytes_as_text(element.name))
        inside = self.comes_to(element, kept[-1] if kept else Inside(), depth, hidden)
        below = kept + [inside] if depth < LEVELS else kept
        for child in element.children:
            self.go(child, below, depth + 1, inside.hidden)
        self.lines.append(">")

    def comes_to(self, element: Element, outside: Inside, depth: int, hidden: bool) -> Inside:
        said, attributes, out = element.said, element.attributes, self.lines
        name = css_tool.lower(element.name)
        if depth >= LEVELS:
            self.left_out["styles_too_deep"] += 1

        # Its display: block, inline, list item or none.
        display = "none" if name in NOTHING else "list-item" if name == "li" else "block" if name in BLOCKS else "inline"
        asked = said.get("display")
        if asked in ("block", "inline", "list-item", "none"):
            display = asked
        elif asked == "initial":
            display = "inline"
        elif asked == "inherit":
            self.left_out["inherits_of_own"] += 1
        if hidden or "hidden" in attributes:
            display = "none"
        now = Inside()
        if display == "none":
            if not hidden and name in NOT_SHOWN:
                self.left_out["not_shown"] += 1
            out.append("C display: none")
            now.hidden = True
            element.came = {"display": "none"}
            return now
        if display != "inline":
            out.append("C display: " + display)
        in_line = display == "inline"

        # How its text is styled.
        text = Text(outside.text)
        if not in_line:
            text.set_bit("raised", False, False)
            text.set_bit("lowered", False, False)
        if name in HEADINGS:
            text.size = as_size(over(outside.text.size * HEADINGS[name][0], 1000))
        elif name in ("small", "sub", "sup"):
            text.size = as_size(over(outside.text.size * 5, 6))
        elif name == "big":
            text.size = as_size(over(outside.text.size * 6, 5))
        given = {"bold": name in BOLD, "italic": name in ITALIC,
                 "underline": name in UNDERLINED and "text-decoration" not in said,
                 "line-through": name in STRUCK and "text-decoration" not in said}
        for bit, on in given.items():
            if on and bit not in text.bits:
                text.set_bit(bit, True, False)
        if in_line and name in ("sup", "sub"):
            text.set_bit("raised", name == "sup", False)
            text.set_bit("lowered", name == "sub", False)
        if name in MONO:
            text.family, text.family_from_book = "mono", False
        set_text(said, outside.text, in_line, 1000 if depth == 0 else self.root_size, text)
        self.left_out["inherits_of_own"] += sum(said.get(side) == "inherit" for side in ("position", "top", "bottom"))
        tag = attributes.get("xml:lang", attributes.get("lang"))
        if tag is not None:
            text.language = self.language(tag, outside.text.language) if tag else 0
        if depth == 0:
            self.root_size = text.size
        root = self.root_size
        out.extend(text.lines("C", self.languages))
        now.text = text

        # How a block's lines are laid out.
        now.align, now.align_from_book = outside.align, outside.align_from_book
        if name in CENTRED:
            now.align, now.align_from_book = "center", False
        if not in_line and name not in ALIGN_IS_NOT_OF_LINES and \
                css_tool.lower(attributes.get("align", "")) in ("left", "right", "center", "justify"):
            now.align, now.align_from_book = css_tool.lower(attributes["align"]), True
        if "text-align" in said:
            asked = said["text-align"]
            now.align = outside.align if asked == "inherit" else asked if asked in ALIGNS else "unset"
            now.align_from_book = True
        if now.align != "unset" or now.align_from_book:
            out.append(f"C align: {now.align}{book(now.align_from_book)}")

        now.indent, now.indent_from_book = outside.indent, outside.indent_from_book
        if "text-indent" in said:
            asked = said["text-indent"]
            if amount(asked):
                now.indent = as_length(asked, text.size, root)
            elif asked != "inherit":
                now.indent = (0, 0, 0)
            elif now.indent is None:
                now.indent = (0, 0, 0)
            now.indent_from_book = True
        if now.indent is not None:
            out.append(f"C indent: {length_text(now.indent)}{book(now.indent_from_book)}")

        now.line_height, now.line_height_from_book = outside.line_height, outside.line_height_from_book
        if "line-height" in said:
            asked = said["line-height"]
            found = amount(asked)
            if found:
                number, unit = found
                if unit in ("number", "em"):
                    now.line_height = ("x", as_size(number))
                elif unit == "%":
                    now.line_height = ("x", as_size(over(number, 100)))
                else:
                    now.line_height = ("length", as_length(asked, text.size, root))
            elif asked != "inherit":
                now.line_height = None
            now.line_height_from_book = True
        if now.line_height is not None:
            kind, value = now.line_height
            out.append("C line-height: " + (f"x{value}" if kind == "x" else length_text(value)) +
                       book(now.line_height_from_book))
        elif now.line_height_from_book:
            out.append("C line-height: normal book")

        # The marker before the items of a list.
        now.lists = outside.lists
        now.marker, now.marker_from_book = outside.marker, outside.marker_from_book
        is_list = name in BULLETED or name in NUMBERED
        if is_list:
            now.lists = min(now.lists + 1, 255)
            now.marker = "decimal" if name in NUMBERED else ("disc", "circle")[now.lists - 1] if now.lists < 3 else "square"
            now.marker_from_book = False
        if (is_list or display == "list-item") and "type" in attributes:
            kind = attributes["type"]
            numbered = {"1": "decimal", "a": "lower-alpha", "A": "upper-alpha", "i": "lower-roman", "I": "upper-roman"}
            if kind in numbered:
                now.marker, now.marker_from_book = numbered[kind], True
            if css_tool.lower(kind) in ("disc", "circle", "square"):
                now.marker, now.marker_from_book = css_tool.lower(kind), True
        if "list-style-type" in said:
            asked = said["list-style-type"]
            now.marker = outside.marker if asked == "inherit" else asked if asked in MARKERS else "disc"
            now.marker_from_book = True
        if display == "list-item":
            out.append(f"C marker: {now.marker}{book(now.marker_from_book)}")

        now.right_to_left = outside.right_to_left
        direction = css_tool.lower(attributes.get("dir", ""))
        if direction in ("rtl", "ltr"):
            now.right_to_left = direction == "rtl"
        if now.right_to_left:
            out.append("C right-to-left")
        # `nowrap` collapses white space as `normal` does, and its lines still wrap.
        now.white_space = "as written" if name in VERBATIM else outside.white_space
        asked = said.get("white-space")
        if asked == "inherit":
            now.white_space = outside.white_space
        elif asked is not None:
            now.white_space = WHITE_SPACES.get(asked, "collapsed")
            self.left_out["nowraps_wrapped"] += 1 if asked == "nowrap" else 0
        now.spaces_as_written = now.white_space == "as written"
        if now.spaces_as_written:
            out.append("C spaces-as-written")
        elif now.white_space == "line ends":
            out.append("C line-ends-as-written")

        # What is not inherited: the space around it.
        now.in_list = outside.in_list or name in LISTS
        em = 0 if name in LISTS and outside.in_list else MARGIN_EM.get(name, 0)
        own = (as_part(over(em * text.size * 64, 1_000_000)), 0, 0)
        side = SIDE_PX.get(name, 0)
        space = {"margin": [own, (0, side * 8, 0), own, (0, (side + (40 if name == "dd" else 0)) * 8, 0)],
                 "padding": [(0, 0, 0), (0, 0, 0), (0, 0, 0), (0, 320 if is_list else 0, 0)]}
        from_book = {"margin": [False] * 4, "padding": [False] * 4}
        is_auto = [False] * 4
        for index, which in enumerate(SIDES):
            for kind in ("margin", "padding"):
                asked = said.get(f"{kind}-{which}")
                if asked is None:
                    continue
                if asked == "inherit":
                    self.left_out["inherits_of_own"] += 1
                    continue
                length = as_length(asked, text.size, root) if amount(asked) else (0, 0, 0)
                if name in PAGE:
                    self.left_out["page_margins"] += 1 if any(length) else 0
                    continue
                space[kind][index] = length
                from_book[kind][index] = True
                if kind == "margin":
                    is_auto[index] = asked == "auto" and which in ("left", "right")
        for kind in ("margin", "padding"):
            for index, which in enumerate(SIDES):
                if any(space[kind][index]) or from_book[kind][index]:
                    shown = "auto" if kind == "margin" and is_auto[index] else length_text(space[kind][index])
                    out.append(f"C {kind}-{which}: {shown}{book(from_book[kind][index])}")

        # Its width and height, the side it is floated to, and where a page may end.
        sizes = {}
        for which in ("width", "height"):
            asked = said.get(which)
            if asked == "inherit":
                self.left_out["inherits_of_own"] += 1
            elif asked is not None and amount(asked):
                sizes[which] = as_length(asked, text.size, root)
                out.append(f"C {which}: {length_text(sizes[which])}")
        # The lines along its top and its bottom. HTML assigns an `hr` a one-pixel inset line on every side, and any
        # other element no line, of medium width; `initial` is the property's initial value.
        borders = {}
        for which in ("top", "bottom"):
            line, width = ("inset", "1px") if name == "hr" else ("none", "3px")
            line_book = width_book = False
            asked = said.get(f"border-{which}-style")
            if asked == "inherit":
                self.left_out["inherits_of_own"] += 1
            elif asked is not None:
                line, line_book = ("none" if asked == "initial" else asked), True
            asked = said.get(f"border-{which}-width")
            if asked == "inherit":
                self.left_out["inherits_of_own"] += 1
            elif asked is not None:
                width, width_book = ("3px" if asked == "initial" else asked), True
            shows = line not in ("none", "hidden") and (amount(width) or (0, ""))[0] > 0
            borders[which] = (shows, line_book or width_book)
            if shows or line_book or width_book:
                out.append(f"C border-{which}" + ("" if shows else ": none") + book(line_book or width_book))
        if said.get("float") in ("left", "right"):
            out.append("C float: " + said["float"])
        elif said.get("float") == "inherit":
            self.left_out["inherits_of_own"] += 1
        keep, keep_from_book = name in HEADINGS, False
        before, after = said.get("break-before"), said.get("break-after")
        if before == "always":
            out.append("C break-before")
        elif before == "avoid":
            self.left_out["breaks_avoided_before"] += 1
        elif before == "inherit":
            self.left_out["inherits_of_own"] += 1
        if after == "inherit":
            self.left_out["inherits_of_own"] += 1
        elif after is not None:
            if after == "always":
                out.append("C break-after")
            keep, keep_from_book = after == "avoid", True
        if keep or keep_from_book:
            out.append(("C keep-with-next" if keep else "C keep-with-next: no") + book(keep_from_book))
        if said.get("break-inside") == "avoid":
            out.append("C keep-together")
        elif said.get("break-inside") == "inherit":
            self.left_out["inherits_of_own"] += 1

        # What it generates before and after its content: a `q` its quotes, until the book's rules say otherwise.
        # An element too deep to keep generates nothing. `quotes` is inherited, and only `none` hides the marks.
        generates = {"before": "none", "after": "none"}
        if depth < LEVELS:
            for which, given in (("before", "open-quote"), ("after", "close-quote")):
                generates[which] = given if name == "q" else "none"
                asked = element.generated.get(which)
                if asked == "inherit":
                    self.left_out["inherits_of_own"] += 1
                elif asked is not None:
                    generates[which] = asked if asked in QUOTES else "none"
                if generates[which] != "none":
                    out.append(f"C {which}: {generates[which]}")
        now.no_quotes = outside.no_quotes
        if said.get("quotes") not in (None, "inherit"):
            now.no_quotes = said["quotes"] == "none"
        if now.no_quotes:
            out.append("C quotes: none")

        # Its first letter.
        letter, floated = None, False
        if element.first_letter:
            letter = Text(text)
            set_text(element.first_letter, text, True, root, letter)
            floated = element.first_letter.get("float") in ("left", "right")
            out.append("F first-letter: floated" if floated else "F first-letter")
            out.extend(letter.lines("F", self.languages))
        element.came = {"display": display, "text": text, "lines": now, "space": space, "from_book": from_book,
                        "auto": is_auto, "sizes": sizes, "floated": said.get("float") in ("left", "right"),
                        "break_before": before == "always", "break_after": after == "always", "keep": keep,
                        "keep_from_book": keep_from_book, "keep_together": said.get("break-inside") == "avoid",
                        "letter": letter, "letter_floated": floated, "borders": borders,
                        "before": generates["before"], "after": generates["after"], "no_quotes": now.no_quotes}
        return now


def styles_lines(sheets: list[bytes], document: bytes, known: list) -> tuple[list[bytes], int, dict, int]:
    """What `bn-css cascade --styles` prints for a document with these sheets; how many elements it has; what was
    left out, by the names in the tool's summary line; and how many languages."""
    styles = Styles(sheets, document, known)
    lines = [line.translate(css_tool.ESCAPES).encode("latin-1") for line in styles.lines]
    return lines, styles.elements, styles.left_out, len(styles.languages)


# ---- What the test makes.

SHEET = rb"""html { font-size: 110%; margin: 1em; padding: 0 } body { margin: 0 5% 2em; padding: 1px; line-height: 1.4 }
h1 { font-size: 2.5rem; margin: 2em 0 1em; text-align: center; page-break-before: always; page-break-after: auto }
h2 { font-weight: normal; font-style: italic; break-after: avoid } h3 { font-size: larger; break-after: always }
p { text-indent: 1.5em; margin: 0; text-align: justify; line-height: 120% } p.first { text-indent: 0 }
p.first::first-letter { float: left; font-size: 3em; font-weight: bold; font-family: Georgia; line-height: 1 }
p.plain::first-letter { font-variant: small-caps }
.small { font-size: small } .big { font-size: 18px } .tiny { font-size: 50% } .none { font-size: 0 }
.rem { font-size: 1.2rem; margin-left: 2rem; line-height: 1.5rem } .px { line-height: 20px; margin: 10px 2.5% -0.5em 1in }
.sans { font-family: "Trade Gothic", sans-serif } .mono { font-family: monospace } .face { font-family: inherit }
.unset { font-family: initial; font-weight: initial; font-style: initial; text-align: initial; line-height: normal }
.b6 { font-weight: 600 } .b5 { font-weight: 500 } .bolder { font-weight: bolder } .lighter { font-weight: lighter }
.upright { font-style: normal } .oblique { font-style: oblique } .caps { font-variant: small-caps }
.osf { font-variant-numeric: oldstyle-nums } .lining { font-variant-numeric: lining-nums tabular-nums }
.figures { font-variant-numeric: inherit }
.u { text-decoration: underline } .s { text-decoration: line-through } .o { text-decoration: overline }
.nou { text-decoration: none } .same { font-weight: inherit; font-style: inherit; font-variant: inherit;
  font-size: inherit; text-align: inherit; text-indent: inherit; line-height: inherit; list-style-type: inherit;
  vertical-align: inherit; text-decoration: inherit }
.up { vertical-align: super } .top { vertical-align: text-top } .down { vertical-align: -0.2em }
.raise { vertical-align: 30% } .base { vertical-align: baseline } .mid { vertical-align: middle }
sub.n, sup.n { vertical-align: baseline; position: relative } sup.n { top: -0.5em } sub.n { bottom: -0.25em }
.nudge { position: relative; top: -2px } .sink { position: relative; bottom: -0.25em } .pct { top: -50% }
.both { position: relative; top: 0.2em; bottom: 1em } .static { position: static; top: -1em }
.rel { position: relative }
.zero { position: relative; top: 0; bottom: 1em } .pos { position: inherit; top: inherit; bottom: inherit }
.block { display: block } .inline { display: inline } .item { display: list-item } .gone { display: none }
.ib { display: inline-block } .own { margin: inherit; padding-left: inherit; width: inherit; float: inherit;
  display: inherit; break-before: inherit; break-after: inherit; break-inside: inherit; height: inherit }
.auto { margin: 0 auto; width: 75% } .autoleft { margin-left: auto; width: 20em; height: 2em } .w { width: auto }
.left { float: left } .right { float: right; break-inside: avoid; break-before: avoid }
.center { text-align: center } .end { text-align: end } .hang { text-indent: -2em; padding-left: 2em }
ol.toc { list-style-type: none } ul.sq { list-style: square inside } .roman { list-style-type: upper-roman }
.reset { list-style: initial; margin: initial; text-indent: initial } .keep { break-after: avoid }
.nq { quotes: none } .aq { quotes: auto } .iq { quotes: initial } q.plain::before, q.plain::after { content: '' }
.say::before { content: open-quote } .say::after { content: close-quote } q.inh::after { content: inherit }
q.no::before { content: no-open-quote } q.no::after { content: normal; content: no-close-quote }
.pw { white-space: pre-wrap } .pl { white-space: PRE-LINE } .nw { white-space: nowrap } .wsn { white-space: normal }
.wsi { white-space: inherit } .wsx { white-space: initial } .bs { white-space: break-spaces }
.tu { text-transform: uppercase } .tl { text-transform: Lowercase } .tc { text-transform: capitalize }
.tn { text-transform: none } .ti { text-transform: inherit } .tx { text-transform: initial }
.tc::first-letter { text-transform: lowercase }
.ls { letter-spacing: 0.12em } .lsb { font-size: 2em; letter-spacing: 0.1em } .lsp { letter-spacing: -1.5px }
.lsr { letter-spacing: .25rem } .lsn { letter-spacing: normal } .lsi { letter-spacing: inherit; font-size: 50% }
.lsx { letter-spacing: initial } .lsh { letter-spacing: 999999em } .lst { letter-spacing: -99999px }
.ls::first-letter { letter-spacing: 3pt; font-size: 3em } .lsb::first-letter { font-size: 2em }
"""

DOCUMENT = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en-GB" lang="fr">
<head><title>Styles</title><style>p { color: red }</style></head>
<body>
<h1>One <small>small</small> <big class="same">big</big></h1><h2>Two <b>bold</b></h2><h3 class="keep">Three</h3>
<h4>Four</h4><h5 class="rem">Five</h5><h6 align="RIGHT">Six</h6>
<p class="first">A <i>slanted <b>and bold <sup>raised <em class="upright">not</em></sup></b></i> start.</p>
<p class="plain small">Small <span class="big">big <span class="tiny">tiny <span class="none">nothing</span></span></span></p>
<div class="px sans"><p class="rem face">In. <code>code <span class="unset">unset</span></code> <kbd class="sans">k</kbd></p>
<pre class="mono">  as
written <span>inside</span></pre><pre class="wsn">collapsed <span class="wsi">inherited</span></pre>
<p class="pw">kept <span class="pl">line ends <i class="nw">no wrap <b class="wsi">inherited</b></i></span>
<span class="wsx">initial</span> <span class="bs">break spaces</span></p>
<p class="tu">upper <span class="tl">lower <i class="ti">inherited</i> <b class="tn">none</b></span>
<span class="tx">initial</span></p><p class="tc">capitalized</p>
<p class="ls">spaced <b class="big">inherits <i class="lsi">inherit</i> <i class="lsn">normal</i></b> <i class="lsb">of its own
size <b class="lsx">initial</b></i> <i class="lsp">closer</i> <i class="lsr">rem</i></p>
<p class="lsh">widest</p><p class="lst">closest</p><p class="lsb">A letter larger</p><p><tt>tt</tt><samp>s</samp><var>v</var><cite>c</cite><dfn>d</dfn></p></div>
<p class="b6">six <span class="b5">five <span class="bolder">er <span class="lighter">light <strong>strong</strong>
</span></span></span><span class="oblique caps">oc</span></p>
<div class="osf"><p>78 <span class="lining">12 <span class="figures">34</span></span> <span class="caps">56</span></p></div>
<p class="u">under <s>struck <u class="nou">both <ins>still</ins></u></s><del class="o">del</del><strike>x</strike>
<span class="s">through</span><span class="nou">none takes nothing away</span></p>
<p>e=mc<sup>2</sup> H<sub>2</sub>O <span class="up">up <span>still <i class="base">base</i></span></span>
<span class="top">top</span><span class="down">down</span><span class="raise">raise</span><span class="mid">mid</span>
<sup class="base">not raised</sup><sub class="up">raised sub</sub><span class="up block">a block is not raised</span>
x<sup class="n">2</sup> x<sub class="n">2</sub>
<span class="nudge">up <span class="sink">back <i class="sink">down</i></span></span>
<sub class="nudge">sub up</sub> <span class="both">down</span> <span class="rel pct">percent</span>
<span class="static">static</span> <span class="zero">zero</span> <span class="rel pos">own</span>
<span class="nudge block">a block is not moved</span></p>
<blockquote class="center"><p>Quoted.</p><p class="end same">End.</p><address>An address</address></blockquote>
<ul><li>disc<ul><li>circle<ul><li>square<ul><li>square still</li></ul></li></ul></li></ul></li>
<li type="CIRCLE">typed</li></ul>
<ol class="toc"><li>none</li><li class="roman">roman</li><li class="reset">disc</li></ol>
<ol type="a" start="3"><li>a</li><li type="I" value="7">I</li><li type="x">unknown</li></ol>
<ol type="A"><li>A<ol><li>decimal<ul class="sq"><li>square</li></ul></li></ol></li></ol>
<menu><li>menu</li></menu><dir type="square"><li>dir</li></dir><dl><dt>term</dt><dd>said</dd></dl>
<figure class="hang"><figcaption>Caption</figcaption></figure><hr/><hr align="center"/>
<table align="center"><caption align="bottom">Cap</caption><thead><tr><th>h</th></tr></thead>
<tbody><tr align="right"><td align="center">c</td><td class="left">l</td></tr></tbody></table>
<center>centred <p>and inside</p></center>
<div class="auto">auto</div><div class="autoleft">auto left</div><div class="w right">right</div>
<span class="left">floated span</span><span class="block">a span that is a block</span>
<div class="inline">a div in a line <p class="inline">and a p</p></div><span class="item">an item</span>
<div class="gone">gone <p>and all inside</p></div><p hidden="hidden">hidden <b>too</b></p>
<div class="ib">inline-block is as it was</div><span class="ib">here too</span><p class="own">its own</p>
<div dir="rtl">right to left <p>inside <span dir="LTR">left again</span><span dir="up">as it was</span></p></div>
<p lang="de">German <span xml:lang="de-CH" lang="it">Swiss</span><span lang="">none</span><span lang="DE">de again</span>
<span lang="a-tag-that-is-longer-than-a-tag-may-be">too long</span></p>
<p style="font-size: 2em; margin-top: 1em; text-indent: 1em; line-height: 2">Twice the size, and its ems.</p>
<math><mi>x</mi></math><ruby>base<rt>note</rt><rp>(</rp></ruby><unknown>an element nothing knows</unknown>
<DIV CLASS="center"><P>In capitals.</P></DIV><svg><title>t</title></svg>
<p class="nq">She said <q>yes <q class="aq">and</q></q> <span class="say iq">this</span> <q class="plain">plain</q>
<q class="inh no">x</q><Q>capital</Q><q class="gone">gone</q><q hidden="">hidden</q></p>
</body>
</html>
""".encode()


def random_sheet(rng: random.Random) -> bytes:
    values = {
        "font-size": ["1.5em", "80%", "12px", "0.9rem", "small", "x-large", "smaller", "larger", "inherit", "0",
                      "initial", "99999em"],
        "font-weight": ["bold", "normal", "bolder", "lighter", "600", "500", "inherit", "initial"],
        "font-style": ["italic", "normal", "oblique", "inherit"], "font-variant": ["small-caps", "normal", "inherit"],
        "font-family": ["Georgia", "sans-serif", "monospace", "\"No Such Face\"", "inherit", "initial", "Zapfino"],
        "line-height": ["1.2", "150%", "1.4em", "18px", "2rem", "normal", "inherit", "0", "initial"],
        "text-align": ["left", "right", "center", "justify", "start", "end", "inherit", "initial"],
        "text-indent": ["1.5em", "-2em", "5%", "10px", "0", "inherit", "initial", "1rem"],
        "text-decoration": ["underline", "line-through", "none", "overline", "inherit"],
        "vertical-align": ["super", "sub", "top", "bottom", "text-top", "text-bottom", "baseline", "middle", "0.3em",
                           "-2px", "50%", "inherit", "0"],
        "margin": ["0", "1em", "1em 2px", "0 auto", "5% 1em 2px", "-1em 0 0 3%", "inherit", "initial", "auto"],
        "margin-left": ["auto", "2em", "-10px", "inherit"], "margin-top": ["3rem", "0", "inherit"],
        "padding": ["0", "1em", "2px 5%", "inherit", "initial"], "padding-left": ["40px", "1.5em", "inherit"],
        "display": ["block", "inline", "list-item", "none", "inline-block", "inherit", "initial"],
        "float": ["left", "right", "none", "inherit"], "width": ["50%", "20em", "auto", "inherit", "100px"],
        "height": ["2em", "auto", "inherit", "10px"],
        "page-break-before": ["always", "avoid", "auto", "inherit"],
        "page-break-after": ["always", "avoid", "auto", "inherit"], "break-inside": ["avoid", "auto", "inherit"],
        "list-style-type": ["none", "disc", "circle", "square", "decimal", "lower-roman", "upper-alpha", "inherit",
                            "initial", "decimal-leading-zero"],
        "list-style": ["none", "square inside", "inherit"],
        "border": ["none", "0", "1px solid", "solid", "thin dotted #000", "inherit", "initial", "hidden 2px"],
        "border-top": ["none", "1px solid black", "0 solid", "inherit"], "border-bottom": ["2px inset", "none"],
        "border-style": ["none", "solid none", "none none solid", "inherit"], "border-width": ["0", "1px 0 3px"],
        "border-top-style": ["solid", "none", "hidden", "inherit", "initial"],
        "border-bottom-width": ["0", "1px", "inherit", "initial", "0.1em"],
        "quotes": ["none", "auto", "inherit", "initial"],
        "white-space": ["normal", "nowrap", "pre", "pre-wrap", "pre-line", "break-spaces", "inherit", "initial"],
        "position": ["relative", "relative", "static", "absolute", "sticky", "inherit", "initial"],
        "text-transform": ["uppercase", "lowercase", "capitalize", "none", "inherit", "initial", "full-width"],
        "letter-spacing": ["0.12em", "2px", "-0.05em", "0.1rem", "normal", "0", "inherit", "initial", "10%", "-0.5pt"],
        "top": ["-0.5em", "0.3em", "-2px", "0", "auto", "-10%", "inherit", "initial"],
        "bottom": ["-0.25em", "0.4em", "1px", "0", "auto", "50%", "inherit"],
        "content": ["open-quote", "close-quote", "no-open-quote", "no-close-quote", "none", "''", "inherit", "normal"],
    }
    selectors = ["html", "body", "p", "div", "span", "h1", "h3", "li", "ul", "ol", "i", "b", "sup", "td", "pre", "u",
                 ".a", ".b", ".c", "p.a", "div .b", "li > .c", "*", "p::first-letter", ".a::first-letter", "blockquote",
                 "hr", "hr.a", "q::before", "q::after", ".b::after", "p:before", "q"]
    lines = []
    for _ in range(rng.randrange(2, 16)):
        chosen = ", ".join(rng.sample(selectors, rng.randrange(1, 3)))
        declarations = []
        for _ in range(rng.randrange(1, 5)):
            name = rng.choice(sorted(values))
            declarations.append(f"{name}: {rng.choice(values[name])}" + (" !important" if rng.random() < 0.1 else ""))
        lines.append(f"{chosen} {{ {'; '.join(declarations)} }}")
    return "\n".join(lines).encode()


def random_document(rng: random.Random, deep: bool = False) -> bytes:
    names = ["div", "p", "span", "h1", "h3", "h6", "ul", "ol", "li", "blockquote", "i", "b", "em", "strong", "sup",
             "sub", "small", "big", "u", "s", "code", "pre", "table", "tr", "td", "th", "center", "dl", "dd", "figure",
             "hr", "a", "q", "DIV", "menu", "head", "rt", "nobody", "address", "caption", "tt", "ins", "del"]
    languages = ["en", "en-GB", "fr", "de", "", "EN", "x-" + "y" * 30] + [f"l{n}" for n in range(20)]

    def element(depth: int) -> str:
        name = rng.choice(names)
        text = "<" + name
        if rng.random() < 0.5:
            text += " class='" + rng.choice(["a", "b", "c", "a b", "c a", ""]) + "'"
        which = rng.random()
        if which < 0.12:
            text += " " + rng.choice(["lang", "xml:lang"]) + "='" + rng.choice(languages) + "'"
        elif which < 0.2:
            text += " lang='" + rng.choice(languages[:4]) + "' xml:lang='" + rng.choice(languages[:4]) + "'"
        if rng.random() < 0.08:
            text += " dir='" + rng.choice(["rtl", "ltr", "RTL", "auto"]) + "'"
        if rng.random() < 0.1:
            text += " align='" + rng.choice(["left", "right", "center", "justify", "CENTER", "middle", ""]) + "'"
        if rng.random() < 0.1:
            text += " type='" + rng.choice(["1", "a", "A", "i", "I", "disc", "Circle", "square", "x"]) + "'"
        if rng.random() < 0.04:
            text += " hidden=''"
        if rng.random() < 0.12:
            text += " style='" + rng.choice(["font-size: 2em; margin: 1em", "display: block", "float: left",
                                             "text-indent: inherit", "font-weight: 700 !important",
                                             "list-style: none", "vertical-align: super; font-size: smaller",
                                             "font-variant-numeric: oldstyle-nums",
                                             "position: relative; top: -0.4em", "bottom: 1px"]) + "'"
        text += ">"
        for _ in range((1 if deep else rng.choice([0, 0, 1, 2, 3])) if depth < (40 if deep else 6) else 0):
            text += element(depth + 1) + rng.choice(["", "", " words "])
        return text + "</" + name + ">"

    return ("<html" + rng.choice(["", " lang='en'", " xml:lang='sv' dir='rtl'"]) + "><head><title>t</title></head>"
            "<body class='" + rng.choice(["", "a", "b"]) + "'>" +
            "".join(element(2) for _ in range(rng.randrange(1, 6))) + "</body></html>").encode()


def compare(tool: str, work: Path, sheets: list[bytes], document: bytes, what: str, known: list) -> tuple[int, dict]:
    """Runs `bn-css cascade --styles` on the document and the sheets; returns how many lines agreed, and what
    was left out."""
    names = []
    for index, sheet in enumerate(sheets):
        names.append(str(work / f"sheet-{index}.css"))
        Path(names[-1]).write_bytes(sheet)
    (work / "document.xhtml").write_bytes(document)
    result = subprocess.run([tool, "cascade", "--styles", str(work / "document.xhtml")] + names, capture_output=True,
                            check=False)
    expect(result.returncode == 0, f"{what}: bn-css exited with {result.returncode}: {result.stderr!r}")
    got = result.stdout.split(b"\n")
    expect(got[-1] == b"", f"{what}: bn-css does not end its last line with a newline")
    got.pop()
    expected, elements, left_out, languages = styles_lines(sheets, document, known)
    for number, (mine, theirs) in enumerate(zip(got, expected)):
        if mine != theirs:
            raise Failure(f"{what}: bn-css prints line {number + 1} as {mine!r}, "
                          f"the second computation has {theirs!r}; "
                          f"the element is {[line for line in got[:number + 1] if line.startswith(b'<')][-1:]!r}, "
                          f"and the lines before it are {got[max(0, number - 6):number]!r}")
    expect(len(got) == len(expected),
           f"{what}: bn-css prints {len(got)} lines, the second computation has {len(expected)}")

    # The summary line: the same checksum, and the same things left out.
    result = subprocess.run([tool, "cascade", "--styles", "--sum", str(work / "document.xhtml")] + names,
                            capture_output=True, check=False)
    said = result.stdout.decode().split()
    expect(result.returncode == 0 and said[:4] == ["styles", f"{css_cascade_tool.checksum(expected):08x}",
                                                   f"elements={elements}", f"lines={len(expected)}"],
           f"{what}: bn-css --sum prints {result.stdout!r}; the second computation has "
           f"{css_cascade_tool.checksum(expected):08x}, {elements} elements, {len(expected)} lines")
    figures = {key: int(value) for key, value in (item.split("=") for item in said[4:])}
    theirs = dict(left_out, languages=languages)
    expect({key: figures.get(key) for key in theirs} == theirs,
           f"{what}: bn-css --sum reports {figures} left out; the second computation has {theirs}")
    return len(got), left_out


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        known = css_tool.known_families(tool)
        lines, left_out = compare(tool, work, [SHEET], DOCUMENT, "the document written for it", known)
        expected, elements, _, languages = styles_lines([SHEET], DOCUMENT, known)
        text = b"\n".join(expected).decode("latin-1")
        expect(elements > 140 and lines > 900, f"only {elements} elements and {lines} lines: too few to test much")
        # The test's own implementation does not simply agree with everything: the computed styles of a few elements
        # are known.
        expect("< h1\nC display: block\nC size: 2750 book\nC text: bold\nC language: en-GB\n"
               "C align: center book\nC line-height: x1400 book\nC margin-top: 5.5em book\nC margin-right: 0 book\n"
               "C margin-bottom: 2.75em book\nC margin-left: 0 book\nC break-before\nC keep-with-next: no book\n" in text,
               "the first heading does not have the expected styles")
        # `pre-line` keeps line ends, `nowrap` and what inherits it collapse, and a `pre` collapses where the book
        # says `normal`.
        expect("C line-ends-as-written\n< i\nC size: 1100 book\nC text: italic\nC family: sans book\n"
               "C language: en-GB\nC align: justify book\nC indent: 1.65625em book\nC line-height: x1200 book\n"
               "< b\n" in text and "C line-height: 20px book\nC margin-top: 1.09375em\n" in text,
               "white-space did not apply as expected")
        # normalize.css puts `sup` and `sub` on the baseline and moves them with `position: relative`.
        expect("< sup\nC size: 917 book\nC text: raised\nC text-book: raised lowered\n" in text and
               "< sub\nC size: 917 book\nC text: lowered\nC text-book: raised lowered\n" in text,
               "position: relative did not raise or lower the text as expected")
        expect("< small\nC size: 2292 book\nC text: bold\n" in text and
               "< dd\nC display: block\nC size: 1100 book\nC language: en-GB\nC line-height: x1400 book\n"
               "C margin-left: 40px\n>" in text, "the small or the dd does not have the expected styles")
        expect(left_out == {"styles_too_deep": 0, "page_margins": 11, "inherits_of_own": 15, "languages_left_out": 1,
                            "breaks_avoided_before": 1, "not_shown": 2, "nowraps_wrapped": 1} and languages == 3,
               f"the second computation leaves out {left_out} of the document written for it, "
               f"with {languages} languages")
        lines += compare(tool, work, [], DOCUMENT, "the document with no sheet", known)[0]

        # Randomly generated style sheets and documents; and some nested deeper than the tool keeps, with more
        # languages than it has room for.
        rng = random.Random(20261125)
        rounds = 0
        seen = {key: 0 for key in left_out}
        for round_ in range(160):
            sheets = [random_sheet(rng) for _ in range(rng.randrange(0, 3))]
            count, left = compare(tool, work, sheets, random_document(rng, deep=round_ % 8 == 7),
                                  f"made at random (round {rounds})", known)
            lines += count
            rounds += 1
            for key, value in left.items():
                seen[key] += value
        expect(all(seen.values()), f"the random documents leave out {seen}: some kind never occurs")

        # The tool rejects what it cannot read.
        expect(subprocess.run([tool, "cascade", "--styles", str(work / "no-such-file.xhtml")], capture_output=True,
                              check=False).returncode == 1, "a missing file should be rejected")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-css cascade --styles agrees with the second computation: {lines} lines, of a document written for "
          f"it and {rounds} made at random")
    return 0


if __name__ == "__main__":
    sys.exit(main())
