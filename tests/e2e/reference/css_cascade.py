"""Computes, a second way, what a document's style sheets assign to each of its
elements (epub/css_rules.h).

It takes the rules from the second CSS parser (css.py) and keeps the whole
document as a tree. It tries every selector of every rule against every element,
and backtracks over each choice that a selector leaves open. It then sorts the
declarations of the matching selectors into the order that CSS defines. The
firmware's cascade keeps no tree, and tries a selector only where it could
match. So the two follow the same rules of CSS but share no code.
"""

from __future__ import annotations

import xml.parsers.expat

from support import Failure

from . import css

SPACE = " \t\n\r\f"
MAX_CLASSES = 16

# The properties, in the order in which the tool prints them.
PROPERTIES = ["font-style", "font-weight", "font-variant", "font-family", "font-size", "line-height", "text-align",
              "text-indent", "text-decoration", "vertical-align", "margin-top", "margin-right", "margin-bottom",
              "margin-left", "padding-top", "padding-right", "padding-bottom", "padding-left", "display", "float",
              "break-before", "break-after", "break-inside", "width", "height", "list-style-type",
              "border-top-style", "border-bottom-style", "border-top-width", "border-bottom-width",
              "font-variant-numeric", "quotes", "white-space", "position", "top", "bottom", "left",
              "text-transform", "letter-spacing", "visibility", "opacity"]


class Element:
    """One element of a document, with what a selector tests."""

    def __init__(self, name: str, attributes: list[tuple[str, str]], parent: "Element | None") -> None:
        self.name = name
        self.attributes = attributes
        self.parent = parent
        self.before = parent.last if parent is not None else None  # The previous element in the same parent.
        self.last: Element | None = None                           # The last child to end so far.

    def attribute(self, name: str) -> str | None:
        for written, value in self.attributes:
            if written == name:
                return value
        return None


def answers(value: str, sign: str, asked: str, any_case: bool) -> bool:
    """Returns whether an attribute whose value is `value` matches the operator
    `sign` with the value `asked`."""
    if any_case:
        value = css.lower(value)
        asked = css.lower(asked)
    if sign == "":
        return True
    if sign == "=":
        return value == asked
    if sign == "~=":
        words = [word for word in split_words(value)]
        return bool(asked) and not any(ch in SPACE for ch in asked) and asked in words
    if sign == "|=":
        return value == asked or value.startswith(asked + "-")
    if sign == "^=":
        return bool(asked) and value.startswith(asked)
    if sign == "$=":
        return bool(asked) and value.endswith(asked)
    if sign == "*=":
        return bool(asked) and asked in value
    raise Failure(f"an unknown attribute selector operator: {sign!r}")


def split_words(text: str) -> list[str]:
    words = []
    word = ""
    for ch in text:
        if ch in SPACE:
            if word:
                words.append(word)
            word = ""
        else:
            word += ch
    if word:
        words.append(word)
    return words


def is_part(part: tuple, element: Element) -> bool:
    """Returns whether one part of a selector, by itself, matches an element."""
    _, name, part_id, classes, asked, first_child = part
    if first_child and element.before is not None:
        return False
    if name and name != css.lower(element.name):
        return False
    if part_id and element.attribute("id") != part_id:
        return False
    if classes:
        written = element.attribute("class")
        has = split_words(written)[:MAX_CLASSES] if written is not None else []
        if any(wanted not in has for wanted in classes):
            return False
    for attribute, sign, value, any_prefix, any_case in asked:
        for written, is_value in element.attributes:
            lowered = css.lower(written)
            if (lowered == attribute or (any_prefix and lowered.rpartition(":")[2] == attribute)) and \
                    answers(is_value, sign, value, any_case):
                break
        else:
            return False
    return True


def holds(parts: list[tuple], index: int, element: Element) -> bool:
    """Returns whether the selector matches as far as the part `index`, with
    `element` matching that part."""
    if not is_part(parts[index], element):
        return False
    if index == 0:
        return True
    joined = parts[index][0]
    if joined == ">":
        return element.parent is not None and holds(parts, index - 1, element.parent)
    if joined == "+":
        return element.before is not None and holds(parts, index - 1, element.before)
    outer = element.parent
    while outer is not None:
        if holds(parts, index - 1, outer):
            return True
        outer = outer.parent
    return False


def bytes_as_text(text: str) -> str:
    """Returns text from a document in the form that the second CSS parser uses:
    one character for each byte of its UTF-8."""
    return text.encode("utf-8").decode("latin-1")


def cascade_lines(sheets: list[bytes], document: bytes, known: list) -> tuple[list[bytes], int]:
    """Returns the lines that `bn-css cascade` prints for a document with these
    sheets, and the number of elements.

    `known` holds the names of the known faces (css.known_families). A list of
    font families is printed as the kind of face that it resolves to, as the
    second CSS parser determines it.
    """
    rules: list[tuple[int, int, dict]] = []
    for order, sheet in enumerate(sheets):
        of_sheet: list[dict] = []
        css.read_css(sheet, of_sheet, known)
        rules += [(order, index, rule) for index, rule in enumerate(of_sheet)]

    out: list[str] = []
    open_elements: list[Element] = []
    count = 0

    def settle(settings: list[tuple], mark: str, properties: list[str] = PROPERTIES) -> None:
        # In cascade order: the last declaration that sets a property wins.
        won: dict[str, str] = {}
        for _, name, value in sorted(settings, key=lambda setting: setting[0]):
            won[name] = value
        out.extend(f"{mark} {name}: {won[name]}" for name in properties if name in won)

    def start(name: str, attributes: list[str]) -> None:
        nonlocal count
        count += 1
        pairs = [(bytes_as_text(attributes[i]), bytes_as_text(attributes[i + 1])) for i in range(0, len(attributes), 2)]
        element = Element(bytes_as_text(name), pairs, open_elements[-1] if open_elements else None)
        open_elements.append(element)
        own: list[tuple] = []
        first_letter: list[tuple] = []
        generated: dict[str, list[tuple]] = {"before": [], "after": []}
        for order, index, rule in rules:
            for selector in rule["selectors"]:
                if not holds(selector["parts"], len(selector["parts"]) - 1, element):
                    continue
                # A rule for `::before` or `::after` sets only `content`, and a
                # rule for any other selector sets everything else.
                pseudo = selector["pseudo"]
                into = generated[pseudo] if pseudo in generated else first_letter if pseudo else own
                for position, (name_set, value, important) in enumerate(rule["declarations"]):
                    if (name_set == "content") == (pseudo in generated):
                        into.append(((important, False, selector["rank"], order, index, position), name_set, value))
        style = element.attribute("style")
        if style is not None:
            position = 0
            for line in css.read_style(style.encode("latin-1"), known):
                text = line.decode("latin-1")
                if text.startswith("D "):
                    name_set, _, value = text[2:].partition(": ")
                    if name_set == "content":
                        continue  # A `style` attribute cannot set a `::before` or an `::after`.
                    important = value.endswith(" !important")
                    # The line has the escapes that the tool prints, and
                    # `settle` needs the value without them.
                    own.append(((important, True, (0, 0, 0), 0, 0, position), name_set,
                                unescaped(value[:-len(" !important")] if important else value)))
                    position += 1
        out.append("< " + element.name)
        settle(own, "P")
        settle(generated["before"], "B", ["content"])
        settle(generated["after"], "A", ["content"])
        settle(first_letter, "F")

    def end(_name: str) -> None:
        closed = open_elements.pop()
        if open_elements:
            open_elements[-1].last = closed
        out.append(">")

    parser = xml.parsers.expat.ParserCreate()
    parser.ordered_attributes = True
    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.Parse(document, True)
    return [line.translate(css.ESCAPES).encode("latin-1") for line in out], count


def unescaped(text: str) -> str:
    """Returns a value without the escapes that the tool prints for a backslash,
    a tab, and a line end."""
    out = ""
    at = 0
    while at < len(text):
        if text[at] == "\\" and at + 1 < len(text):
            out += {"\\": "\\", "n": "\n", "t": "\t", "r": "\r"}.get(text[at + 1], text[at + 1])
            at += 2
        else:
            out += text[at]
            at += 1
    return out
