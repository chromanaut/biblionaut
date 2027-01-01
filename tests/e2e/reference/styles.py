"""Computes the style of each element of a document a second way
(epub/style_stack.h).

This module takes each element's declarations from the second cascade
(css_cascade.py), which shares no code with the firmware's. It keeps the whole
document as a tree, which the firmware does not, and computes each element's
style from its parent's. It has its own list of HTML's default styles. Both
implementations follow the rules in docs/element-styles.md, so a comparison
finds mistakes in following those rules, and not mistakes in the rules
themselves.
"""

from __future__ import annotations

import re
import unicodedata
import xml.parsers.expat

from . import css, css_cascade

LEVELS = 32          # How many open elements the tool keeps.
MAX_LANGUAGES = 15
MAX_LANGUAGE_BYTES = 23

# ---- HTML's default styles for its elements, from HTML's rendering rules.

BLOCKS = set("""address article aside blockquote body caption center dd details dir div dl dt fieldset figcaption
figure footer form h1 h2 h3 h4 h5 h6 header hgroup hr html legend listing main menu nav ol optgroup option p
plaintext pre section summary table tbody td tfoot th thead tr ul xmp""".split())
NOTHING = set("""area base basefont col colgroup datalist head link math meta noembed noframes param rp rt script
source style template title track""".split())
NOT_SHOWN = {"math", "rt"}
QUOTES = {"open-quote", "close-quote", "no-open-quote", "no-close-quote"}
# The treatment of white space for each value of `white-space` that keeps some
# of it.
WHITE_SPACES = {"pre": "as written", "pre-wrap": "as written", "break-spaces": "as written",
                "pre-line": "line ends"}
# The marks that open and close a quotation, and then a quotation inside
# another, by the first subtag of the language. The table has the languages
# whose marks differ from English's, from Unicode's CLDR 49 (THIRD_PARTY.md).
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
# Scripts and regions with other marks than their language, from CLDR 49.
# Chinese in its traditional script has its own marks, if the tag names that
# script or a region that likely uses it (likelySubtags). Portuguese has its own
# in Portugal and in the regions whose parent locale is Portugal's
# (parentLocales), and French in Canada and in Switzerland.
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
CENTRED = {"caption", "center"}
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


# The most marks after a letter that the importer composes with it
# (epub::MarkComposer::kMostMarks).
MOST_MARKS = 30


def marks_of(tag: str) -> str:
    """Returns the quotation marks for a language tag: open, close, inner open,
    and inner close. The script is a subtag of four letters before the region,
    which has two letters. A subtag of one character begins an extension."""
    subtags = re.split("[-_]", css.lower(tag))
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
    """Returns the character that NFC makes from two characters, if they are its
    canonical decomposition in Python's Unicode data, or None. It does not find
    Hangul syllables, which have no decomposition in that data. The tests'
    documents have none."""
    made = unicodedata.normalize("NFC", first + second)
    if len(made) == 1 and unicodedata.decomposition(made).split() == [f"{ord(first):04X}", f"{ord(second):04X}"]:
        return made
    return None


def composed(text: str) -> str:
    """Composes a run of text as the importer does (epub/mark_composer.h).

    First, it sorts the marks after each letter by their combining classes. A
    run of marks has at most MOST_MARKS, and a longer one is cut. Then it
    composes the letter with each mark, and with a starter directly after the
    letter, if Unicode composes the two and nothing between them blocks it, as
    in the sample code of UAX #15. Unlike NFC, it does not decompose the text
    first.
    """
    ordered: list[str | None] = []  # None marks a cut in a run of marks.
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
    starter = -1  # The letter's index in `out`, or -1.
    last = 0  # The combining class of the last character after it.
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
    """Returns a / b, rounded to the nearest integer, with halves away from
    zero."""
    return (a + b // 2) // b if a >= 0 else -((-a + b // 2) // b)


def as_size(size: int) -> int:
    return max(0, min(65535, size))


def as_part(part: int) -> int:
    return max(-32768, min(32767, part))


def amount(text: str):
    """Reads a length as the tool prints one. Returns (thousandths, unit), with
    the unit "number" for a plain number, or None for a word."""
    match = LENGTH.match(text)
    if not match:
        return None
    thousandths = int(match.group(2)) * 1000 + int((match.group(3) or "").ljust(3, "0")[:3])
    return (-thousandths if match.group(1) else thousandths), match.group(4) or "number"


def as_length(text: str, size: int, root: int) -> tuple[int, int, int]:
    """Returns (64ths of the reader's text size, 8ths of a pixel, 64ths of a
    percent of the page's width)."""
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
    """The style of text."""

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
    """Applies a sheet's declarations about text, `said`, to `text`. `outside`
    supplies the values for `inherit`."""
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
        # An em is the element's own size, which the code above computed. A word
        # is `inherit` or adds no spacing.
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
        shift = (amount(where) or (0, ""))[0]
        raised = shift > 0 or where in ("super", "top", "text-top")
        lowered = shift < 0 or where in ("sub", "bottom", "text-bottom")
        if raised == lowered:  # Neither: it keeps the position of the text around it.
            raised, lowered = "raised" in outside.bits, "lowered" in outside.bits
        text.set_bit("raised", raised, True)
        text.set_bit("lowered", lowered, True)
    # `position: relative` moves the text one step: down for `top`, or up for
    # `bottom` if `top` is `auto`. A percentage, `inherit`, and `initial` count
    # as `auto`.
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
    """The properties that an element passes on to the elements inside it."""

    def __init__(self) -> None:
        self.hidden = False
        self.text = Text()
        self.align = "unset"
        self.align_from_book = False
        self.indent = None  # A length, or None if no declaration sets one.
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
        self.invisible = False    # From `visibility`, which an inner element can reset.
        self.transparent = False  # From an `opacity` of 0 on the element or any around it.

    def shows_pictures(self) -> bool:
        """Returns whether a picture directly inside the element shows."""
        return not self.invisible and not self.transparent

    def shows_text(self) -> bool:
        """Returns whether text directly inside the element shows. Text of size
        zero does not."""
        return self.shows_pictures() and self.text.size > 0


class Generated(str):
    """Text that an element generates before its content, or, with `after`,
    after it."""

    after = False


class Element:
    def __init__(self, name: str, attributes: dict[str, str]) -> None:
        self.name = name
        self.attributes = attributes
        self.children: list[Element] = []
        # The elements and the pieces of text inside it, in order. A reference
        # to an entity is "&".
        self.content: list[Element | str] = []
        self.said: dict[str, str] = {}
        self.first_letter: dict[str, str] = {}
        # The `content` of the rules for its `::before` and its `::after`, by "before" and "after".
        self.generated: dict[str, str] = {}
        # Its computed style, by name, for the modules that build on it. An
        # element with display none has only "display".
        self.came: dict = {}
        # The byte offsets in the document of its start tag and its end tag.
        self.at = self.end_at = 0


class Styles:
    """The computed style of every element of a document, as the lines that
    `bn-css cascade --styles` prints."""

    def __init__(self, sheets: list[bytes], document: bytes, known: list, entity=None,
                 language: str | None = None, closed_at: int | None = None) -> None:
        # `entity` returns the text for a reference to an entity that the
        # document does not declare, from its name. Without it, every such
        # reference is "&".
        #
        # If the caller gives the book's language, the constructor puts the
        # quotation marks that elements generate into their content. The
        # importer does the same, and the tool does not.
        #
        # An element whose end tag is at or after `closed_at` generates nothing
        # after its content. A test adds those end tags to close a document that
        # stops being well-formed there, and the importer never reaches them.
        self.closed_at = closed_at
        # The declarations for each element, in order, from the Python cascade.
        cascade, _ = css_cascade.cascade_lines(sheets, document, known)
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

        # The whole document, as a tree.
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
            # Expat may report the text between two tags in several pieces.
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

        # Composes each run of text between two tags, as the importer does.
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
                         "not_shown": 0, "nowraps_wrapped": 0}
        for element in root:
            self.go(element, [], 0, False)
        if language is not None:
            self.quotes = 0
            for element in root:
                self.generate(element, language)

    def generate(self, element: Element, language: str) -> None:
        """Inserts the marks that an element and its contents generate, in the
        document's order, and counts how deeply quotations are nested. A picture
        and a line end generate nothing."""
        came = element.came
        if came["display"] == "none":
            return
        name = css.lower(element.name)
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
        """Returns the text that a quote generates, by CSS's rules. An open
        quote shows the mark for the depth before it. A close quote shows the
        mark for the depth after it, or no mark if no quotation is open."""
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
        as_bytes = css_cascade.bytes_as_text(tag)
        for number, known in enumerate(self.languages, 1):
            if css.lower(known) == css.lower(as_bytes):
                return number
        if len(self.languages) == MAX_LANGUAGES or len(as_bytes) > MAX_LANGUAGE_BYTES:
            self.left_out["languages_left_out"] += 1
            return outside
        self.languages.append(as_bytes)
        return len(self.languages)

    def go(self, element: Element, kept: list[Inside], depth: int, hidden: bool) -> None:
        """Writes the lines of one element and its contents. `kept` holds the
        values that the elements around it pass on, for the first LEVELS of
        them. `hidden` is whether any of them, at any depth, has display
        none."""
        self.lines.append("< " + css_cascade.bytes_as_text(element.name))
        inside = self.comes_to(element, kept[-1] if kept else Inside(), depth, hidden)
        below = kept + [inside] if depth < LEVELS else kept
        for child in element.children:
            self.go(child, below, depth + 1, inside.hidden)
        self.lines.append(">")

    def comes_to(self, element: Element, outside: Inside, depth: int, hidden: bool) -> Inside:
        said, attributes, out = element.said, element.attributes, self.lines
        name = css.lower(element.name)
        if depth >= LEVELS:
            self.left_out["styles_too_deep"] += 1

        display = "none" if name in NOTHING else "list-item" if name == "li" else "block" if name in BLOCKS else "inline"
        asked = said.get("display")
        if asked in ("block", "inline", "list-item", "none"):
            display = asked
        elif asked == "initial":
            display = "inline"
        elif asked == "inherit":
            self.left_out["inherits_of_own"] += 1
        # Books put fallback text far to the left of the page to hide it beside
        # an illustration that shows the same.
        offset, unit = amount(said.get("left", "auto")) or (0, "")
        far_left = (unit in ("em", "rem") and offset <= -100_000) or (unit == "px" and offset <= -2_048_000)
        if hidden or "hidden" in attributes or (said.get("position") == "absolute" and far_left):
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
        self.left_out["inherits_of_own"] += sum(said.get(side) == "inherit"
                                                for side in ("position", "top", "bottom", "left"))
        tag = attributes.get("xml:lang", attributes.get("lang"))
        if tag is not None:
            text.language = self.language(tag, outside.text.language) if tag else 0
        if depth == 0:
            self.root_size = text.size
        root = self.root_size
        out.extend(text.lines("C", self.languages))
        now.text = text

        now.align, now.align_from_book = outside.align, outside.align_from_book
        if name in CENTRED or (name == "th" and outside.align in ("unset", "start")):
            now.align, now.align_from_book = "center", False
        if not in_line and name not in ALIGN_IS_NOT_OF_LINES and \
                css.lower(attributes.get("align", "")) in ("left", "right", "center", "justify"):
            now.align, now.align_from_book = css.lower(attributes["align"]), True
        if "text-align" in said:
            asked = said["text-align"]
            now.align = outside.align if asked == "inherit" else asked if asked in ALIGNS else "unset"
            now.align_from_book = True
        if now.align != "unset" or now.align_from_book:
            out.append(f"C align: {now.align}{book(now.align_from_book)}")

        now.indent, now.indent_from_book = outside.indent, outside.indent_from_book
        if name == "table" and said.get("text-indent") != "inherit":
            now.indent, now.indent_from_book = None, False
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
            if css.lower(kind) in ("disc", "circle", "square"):
                now.marker, now.marker_from_book = css.lower(kind), True
        if "list-style-type" in said:
            asked = said["list-style-type"]
            now.marker = outside.marker if asked == "inherit" else asked if asked in MARKERS else "disc"
            now.marker_from_book = True
        if display == "list-item":
            out.append(f"C marker: {now.marker}{book(now.marker_from_book)}")

        now.right_to_left = outside.right_to_left
        direction = css.lower(attributes.get("dir", ""))
        if direction in ("rtl", "ltr"):
            now.right_to_left = direction == "rtl"
        if now.right_to_left:
            out.append("C right-to-left")
        # `nowrap` collapses white space as `normal` does. Biblionaut wraps its
        # lines all the same.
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

        # A `visibility` or an `opacity` can also hide its text and its
        # pictures.
        asked = said.get("visibility")
        now.invisible = outside.invisible if asked in (None, "inherit") else asked in ("hidden", "collapse")
        now.transparent = outside.transparent or said.get("opacity") == "0"
        self.left_out["inherits_of_own"] += 1 if said.get("opacity") == "inherit" else 0
        if now.invisible:
            out.append("C invisible")
        if now.transparent:
            out.append("C transparent")

        # The space around the element, which its contents do not inherit.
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

        sizes = {}
        for which in ("width", "height"):
            asked = said.get(which)
            if asked == "inherit":
                self.left_out["inherits_of_own"] += 1
            elif asked is not None and amount(asked):
                sizes[which] = as_length(asked, text.size, root)
                out.append(f"C {which}: {length_text(sizes[which])}")
        # The lines along its top and its bottom. HTML gives an `hr` an inset
        # line of one pixel on every side. Any other element has no line, with a
        # medium width, which is also the value of `initial`.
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
            if shows and not now.shows_pictures():
                shows, line_book = False, True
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
        elif before == "inherit":
            self.left_out["inherits_of_own"] += 1
        if after == "inherit":
            self.left_out["inherits_of_own"] += 1
        elif after is not None:
            if after == "always":
                out.append("C break-after")
            keep, keep_from_book = after == "avoid", True
        if before == "avoid":
            out.append("C keep-with-previous")
        if keep or keep_from_book:
            out.append(("C keep-with-next" if keep else "C keep-with-next: no") + book(keep_from_book))
        if said.get("break-inside") == "avoid":
            out.append("C keep-together")
        elif said.get("break-inside") == "inherit":
            self.left_out["inherits_of_own"] += 1

        # The marks that it generates before and after its content. A `q`
        # generates quotation marks unless the book's rules set other values. An
        # element that is too deep to keep generates nothing. `quotes` is
        # inherited, and only `none` hides the marks.
        generates = {"before": "none", "after": "none"}
        if depth < LEVELS:
            for which, given in (("before", "open-quote"), ("after", "close-quote")):
                generates[which] = given if name == "q" else "none"
                asked = element.generated.get(which)
                if asked == "inherit":
                    self.left_out["inherits_of_own"] += 1
                elif asked is not None:
                    generates[which] = asked if asked in QUOTES else "none"
                if not now.shows_text() and generates[which] in ("open-quote", "close-quote"):
                    generates[which] = "no-" + generates[which]
                if generates[which] != "none":
                    out.append(f"C {which}: {generates[which]}")
        now.no_quotes = outside.no_quotes
        if said.get("quotes") not in (None, "inherit"):
            now.no_quotes = said["quotes"] == "none"
        if now.no_quotes:
            out.append("C quotes: none")

        letter, floated = None, False
        if element.first_letter:
            letter = Text(text)
            set_text(element.first_letter, text, True, root, letter)
            floated = element.first_letter.get("float") in ("left", "right")
            out.append("F first-letter: floated" if floated else "F first-letter")
            out.extend(letter.lines("F", self.languages))
        element.came = {"display": display, "text": text, "lines": now, "space": space, "from_book": from_book,
                        "auto": is_auto, "sizes": sizes, "floated": said.get("float") in ("left", "right"),
                        "break_before": before == "always", "break_after": after == "always",
                        "keep_before": before == "avoid", "keep": keep,
                        "keep_from_book": keep_from_book, "keep_together": said.get("break-inside") == "avoid",
                        "letter": letter, "letter_floated": floated, "borders": borders,
                        "before": generates["before"], "after": generates["after"], "no_quotes": now.no_quotes,
                        # An element that is too deep to keep shows text and
                        # pictures as the deepest kept element does.
                        "shows_text": (now if depth < LEVELS else outside).shows_text(),
                        "shows_pictures": (now if depth < LEVELS else outside).shows_pictures()}
        return now


def styles_lines(sheets: list[bytes], document: bytes, known: list) -> tuple[list[bytes], int, dict, int]:
    """Returns the lines that `bn-css cascade --styles` prints for a document
    with these sheets, the number of its elements, the counts of what was left
    out, by the names in the tool's summary line, and the number of
    languages."""
    styles = Styles(sheets, document, known)
    lines = [line.translate(css.ESCAPES).encode("latin-1") for line in styles.lines]
    return lines, styles.elements, styles.left_out, len(styles.languages)
