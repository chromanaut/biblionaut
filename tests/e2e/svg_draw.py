#!/usr/bin/env python3
"""End-to-end check of `bn-svg draw`, and through it of how the renderer draws a whole SVG file, run by CTest.

The unit tests state what the renderer should draw for files written for
them. This test generates drawings at random: nested groups, every kind of
shape, transforms, paint set by attributes, by `style` and by the rules of
a style sheet (in some drawings inside `defs`), hidden elements, an `svg`
inside another that clips its contents, elements defined in `defs` and
drawn by `use`, shapes filled with linear gradients, stroked shapes, and a
few things that bn-svg does not draw. The test writes each drawing out as
a file in one of the many forms that SVG allows for the same drawing, and
bn-svg draws it.

The test computes the expected picture from the drawing itself, not from
the file, so that it parses nothing in the file a second time. It places
each shape by multiplying out its matrices, flattens the shape's outline
finely, and finds the pixels inside by running lines through each row. It
draws the element that a `use` refers to again where the `use` stands, and
finds which rule of the sheet wins for each shape. It finds a gradient's
gray at the center of each pixel by mapping the center back through the
matrices into the gradient's own space. It computes a stroke as every
point within half the stroke's width of the outline in the shape's own
space (its joins and caps are round), and composites each shape over
those before it by its opacity. None of this shares code with bn-svg.
The two pictures must agree, the picture must be the same however it is
divided into strips and however the file is divided into pieces, and what
bn-svg reports that it left out must be what the drawing contains that
bn-svg does not draw.

usage: svg_draw.py BN_SVG WORK_DIR
"""

from __future__ import annotations

import math
import random
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from support import Failure, expect  # noqa: E402
from svg_tool import counted, curve_of, multiplied, outlines_of, reference_commands, traced  # noqa: E402

IDENTITY = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)


# ---- Drawings made up at random ----


def number(value: float) -> str:
    """A multiple of a quarter, written in its shortest form."""
    text = repr(float(value))
    return text[:-2] if text.endswith(".0") else text


def a_gray(rng: random.Random) -> tuple[str, float]:
    """A color as the file writes it, and the gray that bn-svg should draw it in."""
    if rng.random() < 0.2:
        red, green, blue = rng.randrange(256), rng.randrange(256), rng.randrange(256)
        gray = 0.299 * red + 0.587 * green + 0.114 * blue
        return rng.choice([f"#{red:02x}{green:02x}{blue:02x}", f"rgb({red}, {green},{blue})"]), gray
    level = rng.choice([0x00, 0x33, 0x66, 0x80, 0x99, 0xCC, 0xEE])
    ways = [f"#{level:02x}{level:02x}{level:02x}", f"rgb({level},{level},{level})", f"#{level:02X}{level:02X}{level:02X}"]
    if level % 0x11 == 0:
        ways.append(f"#{level >> 4:x}{level >> 4:x}{level >> 4:x}")
    if level == 0:
        ways.append("black")
    return rng.choice(ways), float(level)


def a_transform(rng: random.Random) -> tuple[str, tuple]:
    """A transform as SVG writes one, mild enough to keep a shape in the picture, and its matrix."""
    text, matrix = [], IDENTITY
    for _ in range(rng.randrange(1, 3)):
        kind = rng.randrange(5)
        if kind == 0:
            x, y = rng.randrange(-24, 25) / 4, rng.randrange(-24, 25) / 4
            text.append(f"translate({number(x)} {number(y)})")
            one = (1.0, 0.0, 0.0, 1.0, x, y)
        elif kind == 1:
            x, y = rng.choice([0.5, 0.75, 1.25, 1.5]), rng.choice([0.5, 0.75, 1.25, 1.5])
            text.append(f"scale({x},{y})")
            one = (x, 0.0, 0.0, y, 0.0, 0.0)
        elif kind == 2:
            degrees, x, y = rng.choice([-30, -10, 15, 45]), rng.randrange(10, 40), rng.randrange(5, 30)
            text.append(f"rotate({degrees} {x} {y})")
            cos, sin = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
            one = (cos, sin, -sin, cos, x - cos * x + sin * y, y - sin * x - cos * y)
        elif kind == 3:
            degrees = rng.choice([-15, 10, 20])
            text.append(f"skewX({degrees})")
            one = (1.0, 0.0, math.tan(math.radians(degrees)), 1.0, 0.0, 0.0)
        else:
            one = (rng.choice([0.75, 1.0, 1.25]), rng.choice([-0.25, 0.0, 0.25]), rng.choice([-0.25, 0.0, 0.25]),
                   rng.choice([0.75, 1.0, 1.25]), float(rng.randrange(-5, 6)), float(rng.randrange(-5, 6)))
            text.append("matrix(" + " ".join(number(value) for value in one) + ")")
        matrix = multiplied(matrix, one)
    return " ".join(text), matrix


def paint_of(rng: random.Random, group: bool) -> dict:
    """The paint properties an element sets. It inherits every property it does not set from its parent."""
    paint: dict = {}
    if rng.random() < (0.3 if group else 0.6):
        paint["fill"] = ("none", None) if rng.random() < 0.1 else a_gray(rng)
    if rng.random() < 0.25:
        paint["fill-opacity"] = rng.choice([0.25, 0.5, 0.75])
    if rng.random() < 0.2:
        # Never so low that a few nested opacities together leave nothing visible.
        paint["opacity"] = rng.choice([0.5, 0.75])
    if rng.random() < 0.3:
        paint["fill-rule"] = rng.choice(["evenodd", "nonzero"])
    if rng.random() < 0.08:
        paint["hidden"] = rng.choice(["display", "visibility"])
    return paint


def a_shape(rng: random.Random, across: float, down: float) -> dict:
    """A shape somewhere in a space `across` wide and `down` high: its element and attributes, and its outlines in that
    space."""
    def x() -> float:
        return rng.randrange(0, int(across * 4)) / 4

    def y() -> float:
        return rng.randrange(0, int(down * 4)) / 4

    kind = rng.choice(["rect", "rect", "round", "circle", "ellipse", "polygon", "polyline", "path", "path"])
    attributes: dict[str, str] = {}
    if kind in ("rect", "round"):
        left, top = x() * 0.7, y() * 0.7
        width, height = 2 + rng.randrange(0, int(across * 2)) / 4, 2 + rng.randrange(0, int(down * 2)) / 4
        left, top = round(left * 4) / 4, round(top * 4) / 4
        attributes = {"x": number(left), "y": number(top), "width": number(width), "height": number(height)}
        if rng.random() < 0.2:
            # Sometimes as a percentage of the space, where a multiple of a quarter percent states the width exactly.
            attributes["width"] = number(100 * width / across) + "%" if (400 * width / across).is_integer() else number(width)
        data = f"M{left} {top}H{left + width}V{top + height}H{left}Z"
        if kind == "round":
            rx = min(rng.choice([0.5, 1.0, 2.0, 3.0]), width / 2)
            ry = min(rng.choice([0.5, 1.0, 2.0, 3.0]), height / 2)
            attributes["rx"], attributes["ry"] = number(rx), number(ry)
            right, bottom = left + width, top + height
            data = (f"M{left + rx} {top}H{right - rx}A{rx} {ry} 0 0 1 {right} {top + ry}V{bottom - ry}"
                    f"A{rx} {ry} 0 0 1 {right - rx} {bottom}H{left + rx}A{rx} {ry} 0 0 1 {left} {bottom - ry}V{top + ry}"
                    f"A{rx} {ry} 0 0 1 {left + rx} {top}Z")
        name, outlines = "rect", ("data", data)
        bounds = (left, top, left + width, top + height)
    elif kind in ("circle", "ellipse"):
        middle = (x(), y())
        radii = (1 + rng.randrange(0, int(across)) / 4, 1 + rng.randrange(0, int(down)) / 4)
        if kind == "circle":
            radii = (radii[0], radii[0])
            attributes = {"cx": number(middle[0]), "cy": number(middle[1]), "r": number(radii[0])}
        else:
            attributes = {"cx": number(middle[0]), "cy": number(middle[1]), "rx": number(radii[0]), "ry": number(radii[1])}
        points = [(middle[0] + radii[0] * math.cos(2 * math.pi * step / 720),
                   middle[1] + radii[1] * math.sin(2 * math.pi * step / 720)) for step in range(720)]
        name, outlines = kind, ("points", [points])
        bounds = (middle[0] - radii[0], middle[1] - radii[1], middle[0] + radii[0], middle[1] + radii[1])
    elif kind in ("polygon", "polyline"):
        points = [(x(), y()) for _ in range(rng.randrange(3, 7))]
        separator = rng.choice([" ", ",", ", "])
        attributes = {"points": rng.choice([" ", "\n  "]).join(f"{number(px)}{separator}{number(py)}" for px, py in points)}
        name, outlines = kind, ("points", [points])
        bounds = (min(px for px, _ in points), min(py for _, py in points), max(px for px, _ in points),
                  max(py for _, py in points))
    else:
        # The box that bn-svg lays a gradient over encloses a curve's control points, and only an arc's ends. This
        # test does not compute that box for a path, so it fills a path only with gradients in user space.
        bounds = None
        data = f"M{number(x())} {number(y())}"
        for _ in range(rng.randrange(2, 6)):
            letter = rng.choice("LLCQSTAHV")
            if letter == "A":
                data += (f"A{number(rng.randrange(4, 60) / 4)} {number(rng.randrange(4, 60) / 4)} {rng.choice([0, 30, -45])} "
                         f"{rng.randrange(2)} {rng.randrange(2)} {number(x())} {number(y())}")
            elif letter in "HV":
                data += letter + number(x() if letter == "H" else y())
            else:
                pairs = {"L": 1, "C": 3, "Q": 2, "S": 2, "T": 1}[letter]
                data += letter + " ".join(f"{number(x())} {number(y())}" for _ in range(pairs))
        data += rng.choice(["Z", "z", ""])
        if rng.random() < 0.3:
            data += f"M{number(x())} {number(y())}l4 0 0 4-4 0z"
        attributes = {"d": data}
        name, outlines = "path", ("data", data)
    shape = {"name": name, "attributes": attributes, "outlines": outlines, "paint": paint_of(rng, False),
             "bounds": bounds}
    if rng.random() < 0.3:
        shape["transform"] = a_transform(rng)
    if rng.random() < 0.3:
        # Round joins and caps, which make the stroke exactly the points within half its width of the outline.
        shape["stroke"] = {"paint": a_gray(rng), "width": rng.choice([0.5, 1.0, 2.0, 3.0, 4.5, 6.0]),
                           "opacity": rng.choice([1.0, 1.0, 0.5, 0.75])}
    return shape


def a_use(rng: random.Random, definitions: list) -> dict:
    """A `use` of one of the elements a drawing defines: which element, where the `use` places it, and the paint
    properties the `use` sets."""
    target = rng.choice(definitions)
    use: dict = {"name": "use", "paint": paint_of(rng, True), "target": target,
                 "attributes": {rng.choice(["href", "xlink:href"]): "#" + target["attributes"]["id"]}}
    if rng.random() < 0.5:
        use["at"] = (rng.randrange(-20, 21) / 4, rng.randrange(-20, 21) / 4)
        use["attributes"].update({"x": number(use["at"][0]), "y": number(use["at"][1])})
    if rng.random() < 0.3:
        use["transform"] = a_transform(rng)
    return use


def a_group(rng: random.Random, across: float, down: float, depth: int, definitions: list | None = None,
            inner: bool = False) -> dict:
    """A group, or an `svg` with its own position and view box, and its contents. With `inner`, always an `svg`,
    with something inside it that extends beyond its edges."""
    group: dict = {"name": "g", "paint": paint_of(rng, True), "children": []}
    inner_across, inner_down = across, down
    if inner or rng.random() < 0.25:
        # A nested svg: its position, its size, and perhaps its own view box and how that box fits.
        place = (rng.randrange(0, int(across / 2)), rng.randrange(0, int(down / 2)), rng.randrange(8, max(int(across), 9)),
                 rng.randrange(8, max(int(down), 9)))
        group.update({"name": "svg", "place": place})
        if rng.random() < 0.4:
            # bn-svg clips its contents to its edges unless `overflow` allows them to show beyond them.
            group["overflow"] = rng.choice(["visible", "auto", "hidden", "scroll"])
        inner_across, inner_down = float(place[2]), float(place[3])
        if rng.random() < 0.7:
            group["box"] = (rng.choice([0, -4, 10]), rng.choice([0, 5]), rng.randrange(10, 60), rng.randrange(10, 60))
            group["fit"] = a_fit(rng)
            inner_across, inner_down = float(group["box"][2]), float(group["box"][3])
    elif rng.random() < 0.5:
        group["transform"] = a_transform(rng)
    for _ in range(rng.randrange(1, 4)):
        if definitions and rng.random() < 0.3:
            group["children"].append(a_use(rng, definitions))
        elif depth < 3 and rng.random() < 0.25:
            group["children"].append(a_group(rng, inner_across, inner_down, depth + 1, definitions))
        else:
            group["children"].append(a_shape(rng, inner_across, inner_down))
    if group["name"] == "svg" and (inner or rng.random() < 0.7):
        # A shape scaled by one and a half and translated, so that part of it lies beyond the edges.
        x, y = -rng.randrange(0, int(inner_across)) / 4, -rng.randrange(0, int(inner_down)) / 4
        group["children"].append({"name": "g", "paint": {}, "children": [a_shape(rng, inner_across, inner_down)],
                                  "transform": (f"translate({number(x)} {number(y)}) scale(1.5)", (1.5, 0.0, 0.0, 1.5, x, y))})
    return group


def a_fit(rng: random.Random) -> tuple[str, str, str] | None:
    """How a view box fits: its alignment across and down, and "meet", "slice" or "none"; or None, if not set."""
    if rng.random() < 0.3:
        return None
    if rng.random() < 0.2:
        return ("Mid", "Mid", "none")
    return (rng.choice(["Min", "Mid", "Max"]), rng.choice(["Min", "Mid", "Max"]), rng.choice(["meet", "meet", "slice"]))


def a_gradient(rng: random.Random, name: str, across: float, down: float, base: dict | None) -> dict:
    """A linear gradient: whether it is in the shape's bounding box or in user space, its endpoints, its transform,
    its spread method, and its stops. With `base`, a gradient that refers to `base` with `href`, sets a few
    attributes itself, and inherits the rest."""
    user = rng.random() < 0.4
    gradient: dict = {"name": "linearGradient", "id": name, "user": user, "set": {}, "paint": {}}
    if base is not None:
        gradient["base"] = base
        user = base["user"]
        gradient["user"] = user
    for end in ("x1", "y1", "x2", "y2"):
        if rng.random() < (0.3 if base is not None else 0.7):
            if user:
                value = (rng.randrange(0, int(across * 4)) if end[0] == "x" else rng.randrange(0, int(down * 4))) / 4
                gradient["set"][end] = (number(value), value)
            elif rng.random() < 0.5:
                value = rng.choice([-0.25, 0.0, 0.25, 0.5, 0.75, 1.0, 1.25])
                gradient["set"][end] = (number(value), value)
            else:
                value = rng.choice([0, 25, 50, 100])
                gradient["set"][end] = (f"{value}%", value / 100)
    if base is None:
        if rng.random() < 0.4:
            gradient["transform"] = a_transform(rng) if user else rng.choice([
                ("rotate(30)", (math.cos(math.radians(30)), math.sin(math.radians(30)), -math.sin(math.radians(30)),
                                math.cos(math.radians(30)), 0.0, 0.0)),
                ("scale(.5 1)", (0.5, 0.0, 0.0, 1.0, 0.0, 0.0)),
                ("translate(.25 0)", (1.0, 0.0, 0.0, 1.0, 0.25, 0.0))])
        if rng.random() < 0.4:
            gradient["spread"] = rng.choice(["pad", "reflect", "repeat"])
        offsets = sorted(rng.choice([0.0, 0.2, 0.25, 0.5, 0.8, 1.0]) for _ in range(rng.randrange(2, 4)))
        gradient["stops"] = []
        for offset in offsets:
            text, gray = a_gray(rng)
            gradient["stops"].append((offset, text, gray, rng.choice([1.0, 1.0, 0.5])))
    return gradient


def resolved(gradient: dict) -> dict:
    """A gradient's attributes, with those it inherits from the gradient its `href` refers to filled in."""
    base = resolved(gradient["base"]) if "base" in gradient else {"set": {}, "spread": "pad", "transform": None}
    ends = dict(base["set"])
    ends.update(gradient["set"])
    return {"user": gradient["user"], "set": ends, "stops": gradient.get("stops", base.get("stops")),
            "spread": gradient.get("spread", base["spread"] if "base" in gradient else "pad"),
            "transform": gradient.get("transform", base["transform"] if "base" in gradient else None)}


def inverted(matrix: tuple) -> tuple | None:
    a, b, c, d, e, f = matrix
    det = a * d - b * c
    if abs(det) < 1e-12:
        return None
    return (d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det)


def a_drawing(rng: random.Random, sheet_inside: bool = False, base_last: bool = False) -> dict:
    """A whole drawing: its size or view box, and its contents. With `base_last`, a gradient that inherits from another
    comes before it in the file."""
    drawing: dict = {"name": "svg", "paint": {}, "children": [], "root": True}
    across, down = float(rng.randrange(30, 80)), float(rng.randrange(20, 60))
    if rng.random() < 0.7:
        drawing["box"] = (rng.choice([0, 0, -10, 25]), rng.choice([0, 0, 5]), across, down)
        drawing["fit"] = a_fit(rng)
        if rng.random() < 0.5:
            drawing["size"] = (rng.choice(["100", "50%", "3in"]), rng.choice(["80", "100%", "40pt"]))
    else:
        drawing["size"] = (number(across), number(down))
    drawing["across"], drawing["down"] = across, down
    # Definitions, which bn-svg draws only where they are used: shapes, groups, and groups that use an earlier
    # definition. The file holds them first, in one or two `defs` elements.
    definitions: list[dict] = []
    if rng.random() < 0.7:
        names = rng.sample(["a", "glyph0", "MJMAIN-31", "E1-MJMATHI-78", "b_2", "leaf.1", "a1"], 3)
        for name in names[:rng.randrange(1, 4)]:
            if definitions and rng.random() < 0.3:
                thing: dict = {"name": "g", "paint": paint_of(rng, True),
                               "children": [a_use(rng, list(definitions)), a_shape(rng, across, down)]}
            elif rng.random() < 0.3:
                thing = a_group(rng, across, down, 2)
            else:
                thing = a_shape(rng, across, down)
            thing.setdefault("attributes", {})["id"] = name
            definitions.append(thing)
        split = rng.randrange(len(definitions) + 1)
        for some in (definitions[:split], definitions[split:]):
            if some:
                drawing["children"].append({"name": "defs", "paint": {}, "children": some})
    # Gradients, in `defs` or not, and perhaps one that inherits from another what it does not set itself.
    gradients: list[dict] = []
    if rng.random() < 0.6:
        gradients.append(a_gradient(rng, "g0", across, down, None))
        if rng.random() < 0.5:
            gradients.append(a_gradient(rng, "g1", across, down, gradients[0]))
        in_order = gradients[::-1] if base_last else gradients
        if rng.random() < 0.5:
            drawing["children"].insert(0, {"name": "defs", "paint": {}, "children": list(in_order)})
        else:
            drawing["children"][0:0] = in_order
    # A style sheet, before everything else: rules for classes and for element names.
    if rng.random() < 0.6:
        rules = []
        for number_of in range(rng.randrange(1, 4)):
            setting: dict = {}
            if gradients and rng.random() < 0.3:
                chosen = rng.choice(gradients)
                setting["fill"] = (f"url(#{chosen['id']})", ("gradient", chosen))
            else:
                setting["fill"] = a_gray(rng)
            if rng.random() < 0.3:
                setting["fill-opacity"] = rng.choice([0.5, 0.75])
            rules.append(("class", f"k{number_of}", setting))
        if rng.random() < 0.5:
            rules.insert(rng.randrange(len(rules) + 1), ("element", rng.choice(["rect", "circle", "polygon"]),
                                                         {"fill": a_gray(rng)}))
        drawing["sheet"] = rules
        sheet = {"name": "style", "paint": {}, "rules": rules}
        holding = next((child for child in drawing["children"] if child["name"] == "defs"), None)
        if sheet_inside and holding is not None:
            # Inside the first `defs`, before its other contents: bn-svg keeps the sheet's text with the other
            # definitions, and still applies it as a sheet.
            holding["children"].insert(0, sheet)
            drawing["sheet_inside"] = True
        else:
            drawing["children"].insert(0, sheet)
    for _ in range(rng.randrange(2, 5)):
        kind = rng.random()
        if definitions and kind < 0.3:
            drawing["children"].append(a_use(rng, definitions))
        elif kind < 0.4:
            # An svg whose `overflow` allows its contents to show beyond its edges.
            showing = a_group(rng, across, down, 1, definitions, True)
            showing["overflow"] = rng.choice(["visible", "auto"])
            drawing["children"].append(showing)
        elif kind < 0.5:
            # An svg in a group that rotates it, so that bn-svg draws it unclipped.
            degrees = rng.choice([-30, 15, 45])
            cos, sin = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
            drawing["children"].append({"name": "g", "paint": {}, "transform": (f"rotate({degrees})", (cos, sin, -sin, cos, 0.0, 0.0)),
                                        "children": [a_group(rng, across, down, 2, definitions, True)]})
        elif kind < 0.7:
            drawing["children"].append(a_group(rng, across, down, 1, definitions))
        else:
            drawing["children"].append(a_shape(rng, across, down))
    # Classes, and fills of gradients, for some of the shapes.
    classes = [name for kind, name, _ in drawing.get("sheet", []) if kind == "class"] + ["unknown"]

    def dress(element: dict) -> None:
        for child in element.get("children", []):
            dress(child)
        if "outlines" not in element:
            return
        if drawing.get("sheet") and rng.random() < 0.5:
            element["attributes"]["class"] = " ".join(rng.sample(classes, rng.randrange(1, min(3, len(classes)) + 1)))
        if gradients and rng.random() < 0.3:
            chosen = rng.choice(gradients)
            if chosen["user"] or element["bounds"] is not None:
                element["paint"]["fill"] = (f"url(#{chosen['id']})", ("gradient", chosen))

    for child in drawing["children"]:
        dress(child)
    for thing in definitions:
        dress(thing)
    # Elements that bn-svg does not draw: it must report each as left out, or the element must have no effect.
    drawing["extras"] = [extra for extra in (
        ("<text x='5' y='9'>Words</text>", "text"),
        ("<use href='#nothing' x='3'/>", "a use of an undefined element"),
        ("<image href='picture.png' width='9' height='9'/>", "a picture"),
        ("<defs><rect width='999' height='999'/><path d='M0 0h999v999z'/></defs>", None),
        ("<title>A drawing</title><desc>Made up</desc>", None),
        ("<!-- a comment, with <rect width='999' height='999'/> in it -->", None),
        ("<style>g rect { fill: #000 }</style>", "ignored style sheet content"),
        ("<ellipse rx='9' ry='9' fill='url(#round)'/><defs><radialGradient id='round'/></defs>",
         "a paint other than an earlier linear gradient"),
    ) if rng.random() < 0.25]
    return drawing


# ---- A drawing written out as a file ----


def written_rules(rng: random.Random, rules: list) -> str:
    """A style sheet's rules, in one of the ways they can be written."""
    text = rng.choice(["", "<![CDATA[", "\n  /* made up */ "])
    closing = "]]>" if text == "<![CDATA[" else ""
    for kind, name, setting in rules:
        selector = ("." if kind == "class" else "") + name
        if kind == "class" and rng.random() < 0.3:
            selector += rng.choice([", .never", " ,unknown-element"])
        declarations = [f"{property}{rng.choice([':', ' : '])}{value[0] if isinstance(value, tuple) else value}"
                        for property, value in setting.items()]
        if rng.random() < 0.3:
            declarations.insert(0, "font-family: 'A; B', serif")
        text += selector + rng.choice(["{", " { "]) + "; ".join(declarations) + rng.choice(["}", ";}", " }"]) + "\n"
    return text + closing


def written_gradient(rng: random.Random, gradient: dict, indent: str) -> str:
    attributes = [("id", gradient["id"])]
    if "base" in gradient:
        attributes.append((rng.choice(["href", "xlink:href"]), "#" + gradient["base"]["id"]))
    if gradient["user"] and ("base" not in gradient or rng.random() < 0.5):
        attributes.append(("gradientUnits", "userSpaceOnUse"))
    elif not gradient["user"] and rng.random() < 0.3:
        attributes.append(("gradientUnits", "objectBoundingBox"))
    attributes += [(end, text) for end, (text, _) in gradient["set"].items()]
    if "transform" in gradient:
        attributes.append(("gradientTransform", gradient["transform"][0]))
    if "spread" in gradient:
        attributes.append(("spreadMethod", gradient["spread"]))
    rng.shuffle(attributes)
    text = indent + "<linearGradient" + "".join(f" {name}='{value}'" for name, value in attributes)
    if "stops" not in gradient:
        return text + "/>\n"
    text += ">\n"
    for offset, colour, _, opacity in gradient["stops"]:
        offset_text = rng.choice([number(offset), f"{number(offset * 100)}%"])
        if rng.random() < 0.5:
            text += f"{indent}  <stop offset='{offset_text}' stop-color='{colour}'" + (
                f" stop-opacity='{opacity}'" if opacity != 1.0 else "") + "/>\n"
        else:
            text += f"{indent}  <stop offset='{offset_text}' style='stop-color:{colour}" + (
                f";stop-opacity:{opacity}" if opacity != 1.0 else "") + "'/>\n"
    return text + indent + "</linearGradient>\n"


def written(rng: random.Random, element: dict, indent: str = "", long_data: bool = False) -> str:
    """An element and its contents, written in one of the many forms SVG allows. With `long_data`, most path data has so
    much space in it that bn-svg cannot hold it inside its renderer."""
    if element["name"] == "style":
        return indent + "<style type='text/css'>" + written_rules(rng, element["rules"]) + "</style>\n"
    if element["name"] == "linearGradient":
        return written_gradient(rng, element, indent)
    attributes: list[tuple[str, str]] = list(element.get("attributes", {}).items())
    if element.get("root"):
        attributes.append(("xmlns", "http://www.w3.org/2000/svg"))
        attributes.append(("xmlns:xlink", "http://www.w3.org/1999/xlink"))
        if "size" in element:
            attributes += [("width", element["size"][0]), ("height", element["size"][1])]
    if "place" in element:
        attributes += list(zip(("x", "y", "width", "height"), (number(value) for value in element["place"])))
    if "overflow" in element:
        attributes.append(("overflow", element["overflow"]))
    if "box" in element:
        attributes.append(("viewBox", rng.choice([" ", ",", ", "]).join(number(value) for value in element["box"])))
        if element.get("fit"):
            across, down, mode = element["fit"]
            text = "none" if mode == "none" else f"x{across}Y{down}" + ("" if mode == "meet" and rng.random() < 0.5 else " " + mode)
            attributes.append(("preserveAspectRatio", text))
    if "transform" in element:
        attributes.append(("transform", element["transform"][0]))

    # Paint properties go in attributes, in `style`, or some in each, and `style` overrides an attribute that
    # sets a different value.
    paint = element["paint"]
    said: dict[str, str] = {}
    if "fill" in paint:
        said["fill"] = paint["fill"][0]
    for name in ("fill-opacity", "opacity", "fill-rule"):
        if name in paint:
            said[name] = str(paint[name])
    stroke = element.get("stroke")
    if stroke:
        said["stroke"] = stroke["paint"][0]
        if stroke["width"] != 1.0 or rng.random() < 0.5:
            said["stroke-width"] = number(stroke["width"])
        said["stroke-linejoin"] = "round"
        said["stroke-linecap"] = "round"
        if stroke["opacity"] != 1.0:
            said["stroke-opacity"] = str(stroke["opacity"])
    if paint.get("hidden") == "display":
        said["display"] = "none"
    elif paint.get("hidden") == "visibility":
        said["visibility"] = "hidden"
    style = []
    element["styled"] = set()
    for name, value in said.items():
        way = rng.randrange(4)
        if way == 0:
            style.append(f"{name}:{value}")
            element["styled"].add(name)
        elif way == 1:
            style.append(f" {name} : {value} ")
            element["styled"].add(name)
            attributes.append((name, "#123456" if name == "fill" else "inherit"))
        else:
            attributes.append((name, value))
    if style:
        attributes.append(("style", ";".join(style) + rng.choice(["", ";"])))
    rng.shuffle(attributes)

    text = indent + "<" + element["name"]
    for name, value in attributes:
        quote = rng.choice("'\"")
        if name == "d" and rng.random() < 0.2:
            value = value.replace(" ", "&#32;", 1)
        if name == "d" and long_data and rng.random() < 0.8:
            value = value.replace(" ", " " * rng.randrange(100, 400))
        text += rng.choice([" ", "  ", "\n" + indent + "    "]) + name + rng.choice(["=", " = "]) + quote + value + quote
    children = element.get("children")
    if children is None:
        return text + rng.choice(["/>", " />", f"></{element['name']}>"]) + "\n"
    text += ">\n"
    for child in children:
        text += written(rng, child, indent + "  ", long_data)
    for extra, _ in element.get("extras", []):
        text += indent + "  " + extra + "\n"
    return text + indent + f"</{element['name']}>\n"


# ---- The picture a drawing should make ----


def fitted(box, space, fit) -> tuple:
    """The matrix that fits a view box into a space, as SVG specifies for `preserveAspectRatio`."""
    across, down, mode = fit or ("Mid", "Mid", "meet")
    scale_x, scale_y = space[2] / box[2], space[3] / box[3]
    if mode != "none":
        scale_x = scale_y = min(scale_x, scale_y) if mode == "meet" else max(scale_x, scale_y)
    part = {"Min": 0.0, "Mid": 0.5, "Max": 1.0}
    return (scale_x, 0.0, 0.0, scale_y, space[0] - box[0] * scale_x + part[across] * (space[2] - box[2] * scale_x),
            space[1] - box[1] * scale_y + part[down] * (space[3] - box[3] * scale_y))


def moved(point, matrix):
    return (matrix[0] * point[0] + matrix[2] * point[1] + matrix[4], matrix[1] * point[0] + matrix[3] * point[1] + matrix[5])


class Picture:
    def __init__(self, width: int, height: int):
        self.width, self.height = width, height
        self.gray = [[255.0] * width for _ in range(height)]
        self.sure = [[True] * width for _ in range(height)]
        self.left_out: set[str] = set()
        self.shapes = 0
        self.strokes = 0
        self.uses = 0
        self.cut = 0  # Pixels in which something was clipped, wholly or partly,
        self.uncut = 0  # and those in which something showed beyond the edges of an svg that allows it.
        self.turned = 0  # Nested svgs drawn unclipped because they are rotated or skewed.
        self.styled = 0  # Shapes that a rule of a sheet styled,
        self.graded = 0  # and pixels in which a gradient was drawn,
        self.stroked = 0  # and pixels wholly inside a stroke.
        self.sheet: list = []
        # Whether bn-svg's arithmetic could legitimately produce different results for this drawing from these.
        self.doubtful = False

    def draw(self, element: dict, matrix: tuple, handed: dict, box: tuple | None = None,
             beyond: tuple | None = None) -> None:
        """Draws an element and its contents over the picture. `handed` holds what the element inherits from its
        parent, and `box` the edges it is clipped to, in pixels, if it is inside an `svg` that clips. `beyond` holds
        the edges of an `svg` around it that does not clip, kept only to count what shows beyond them."""
        paint = element["paint"]
        if paint.get("hidden") == "display" or element["name"] in ("defs", "style", "linearGradient"):
            return
        if "outlines" in element and self.sheet:
            # What the sheet's rules set, where `style` sets nothing different: a class overrides an element name,
            # and a later rule overrides an earlier one.
            classes = element["attributes"].get("class", "").split()
            won: dict = {}
            for counts in (0, 1):
                for kind, name, setting in self.sheet:
                    if (kind, counts) == ("element", 0) and name == element["name"] or (
                            (kind, counts) == ("class", 1) and name in classes):
                        won.update(setting)
            won = {name: value for name, value in won.items() if name not in element.get("styled", set())}
            if won:
                self.styled += 1
                paint = dict(paint)
                paint.update(won)
        state = dict(handed)
        if "fill" in paint:
            state["fill"] = paint["fill"][1]
        if "fill-opacity" in paint:
            state["fill-opacity"] = paint["fill-opacity"]
        if "fill-rule" in paint:
            state["fill-rule"] = paint["fill-rule"]
        if paint.get("hidden") == "visibility":
            state["hidden"] = True
        # Opacity belongs to the element itself. bn-svg applies a group's opacity to each shape inside it, and reports
        # that.
        state["opacity"] = handed["opacity"] * paint.get("opacity", 1.0)

        if element["name"] == "use":
            # Draws the element it refers to as if that element stood here: the matrix applies the use's transform
            # and then the move to the use's x and y, and the element uses the use's paint wherever it sets none.
            if "transform" in element:
                matrix = multiplied(matrix, element["transform"][1])
            if "at" in element:
                matrix = multiplied(matrix, (1.0, 0.0, 0.0, 1.0, element["at"][0], element["at"][1]))
            if "opacity" in paint:
                self.left_out.add("opacity on a group")
            self.uses += 1
            self.draw(element["target"], matrix, state, box, beyond)
            return

        if "children" in element:
            if "place" in element:
                place = tuple(float(value) for value in element["place"])
                # The size that a percentage inside it refers to.
                state["view"] = (float(element["box"][2]), float(element["box"][3])) if "box" in element else (place[2], place[3])
                if element.get("overflow") in ("visible", "auto"):
                    if (matrix[1] == 0.0 and matrix[2] == 0.0) or (matrix[0] == 0.0 and matrix[3] == 0.0):
                        one = moved((place[0], place[1]), matrix)
                        other = moved((place[0] + place[2], place[1] + place[3]), matrix)
                        beyond = (min(one[0], other[0]), min(one[1], other[1]), max(one[0], other[0]), max(one[1], other[1]))
                else:
                    if (matrix[1] == 0.0 and matrix[2] == 0.0) or (matrix[0] == 0.0 and matrix[3] == 0.0):
                        # Its edges run along the rows and columns of pixels: bn-svg clips its contents to
                        # them, and to the edges of whatever contains it.
                        one = moved((place[0], place[1]), matrix)
                        other = moved((place[0] + place[2], place[1] + place[3]), matrix)
                        edges = (min(one[0], other[0]), min(one[1], other[1]), max(one[0], other[0]), max(one[1], other[1]))
                        box = edges if box is None else (max(box[0], edges[0]), max(box[1], edges[1]),
                                                         min(box[2], edges[2]), min(box[3], edges[3]))
                    else:
                        # Rotated or skewed, it is drawn unclipped, and bn-svg reports that. Rotations that
                        # nearly cancel each other could come out as no rotation at all in bn-svg's arithmetic.
                        self.left_out.add("the edges of a rotated or skewed nested svg")
                        self.doubtful = self.doubtful or (abs(matrix[1]) < 1e-6 and abs(matrix[2]) < 1e-6)
                        self.turned += 1
                inner = fitted(element["box"], place, element.get("fit")) if "box" in element else (1.0, 0.0, 0.0, 1.0, place[0], place[1])
                matrix = multiplied(matrix, inner)
            elif "transform" in element:
                matrix = multiplied(matrix, element["transform"][1])
            if "opacity" in paint:
                self.left_out.add("opacity on a group")
            for child in element["children"]:
                self.draw(child, matrix, state, box, beyond)
            return

        if "transform" in element:
            matrix = multiplied(matrix, element["transform"][1])
        if state["hidden"]:
            return
        self.fill(element, matrix, state, box, beyond)
        if element.get("stroke"):
            self.stroke(element, matrix, state, box)

    def fill(self, element: dict, matrix: tuple, state: dict, box: tuple | None, beyond: tuple | None) -> None:
        if state["fill"] is None:
            return
        shade = None
        unknown = False  # A gradient over a box this test does not compute: it compares no pixel the shape covers.
        if isinstance(state["fill"], tuple):
            gradient = resolved(state["fill"][1])
            unknown = not gradient["user"] and element["bounds"] is None and bool(gradient["stops"])
            if not unknown:
                shade = shade_of(gradient, matrix, element["bounds"], state["view"])
                if shade is None:
                    return
        kind, what = element["outlines"]
        outlines = outlines_of(what, matrix) if kind == "data" else [[moved(point, matrix) for point in points] for points in what]
        cover, plain = counted(outlines, self.width, self.height, state["fill-rule"])
        solid = state["fill-opacity"] * state["opacity"]
        self.shapes += 1
        for row in range(self.height):
            for pixel in range(self.width):
                # The share of the pixel that lies inside the edges it is clipped to.
                share = 1.0
                if box is not None:
                    share = (max(0.0, min(pixel + 1.0, box[2]) - max(float(pixel), box[0])) *
                             max(0.0, min(row + 1.0, box[3]) - max(float(row), box[1])))
                if share < 1.0 and (cover[row][pixel] > 0 or not plain[row][pixel]):
                    self.cut += 1
                if beyond is not None and cover[row][pixel] > 0.5 and not (
                        beyond[0] <= pixel and pixel + 1 <= beyond[2] and beyond[1] <= row and row + 1 <= beyond[3]):
                    self.uncut += 1
                if share == 0.0:
                    continue
                if not plain[row][pixel] or (unknown and cover[row][pixel] > 0):
                    self.sure[row][pixel] = False
                elif cover[row][pixel] > 0:
                    if share < 1.0 and cover[row][pixel] < 0.999:
                        # An edge of the shape and an edge it is clipped to, in one pixel: how much of the
                        # pixel the shape covers does not determine how much of the shape lies on the inner side of
                        # the clip.
                        self.sure[row][pixel] = False
                    elif shade is not None:
                        gray, alpha = shade(pixel + 0.5, row + 0.5)
                        self.gray[row][pixel] += (gray - self.gray[row][pixel]) * cover[row][pixel] * share * solid * alpha
                        self.graded += 1
                    else:
                        self.gray[row][pixel] += (state["fill"] - self.gray[row][pixel]) * cover[row][pixel] * share * solid


    def stroke(self, element: dict, matrix: tuple, state: dict, box: tuple | None) -> None:
        """Draws a shape's stroke over the picture: every point within half the stroke's width of the outline, in the
        shape's own space. The test compares a pixel only if all its sample points lie on one side of the stroke's
        edge, with room to spare."""
        stroke = element["stroke"]
        back = inverted(matrix)
        if back is None:
            self.doubtful = True
            return
        self.strokes += 1
        half = stroke["width"] / 2
        solid = stroke["opacity"] * state["opacity"]

        def size(m: tuple) -> float:
            return math.sqrt(m[0] ** 2 + m[1] ** 2 + m[2] ** 2 + m[3] ** 2)

        # The farthest apart that two points of one pixel can be in the shape's space, and the farthest that the
        # stroke's half-width reaches in pixels.
        margin = 0.75 * size(back)
        reach = half * size(matrix) + 2
        tries = [((i + 0.5) / 4, (j + 0.5) / 4) for j in range(4) for i in range(4)]
        nearest: dict[tuple[int, int], list[float]] = {}
        for points, closed in stroke_parts(element):
            lines = list(zip(points, points[1:])) + ([(points[-1], points[0])] if closed else [])
            for a, b in lines:
                one, other = moved(a, matrix), moved(b, matrix)
                for row in range(max(0, math.floor(min(one[1], other[1]) - reach)),
                                 min(self.height, math.floor(max(one[1], other[1]) + reach) + 1)):
                    for pixel in range(max(0, math.floor(min(one[0], other[0]) - reach)),
                                       min(self.width, math.floor(max(one[0], other[0]) + reach) + 1)):
                        far = nearest.setdefault((pixel, row), [math.inf] * len(tries))
                        for index, (dx, dy) in enumerate(tries):
                            far[index] = min(far[index], from_line(moved((pixel + dx, row + dy), back), a, b))
        for (pixel, row), far in nearest.items():
            share = 1.0
            if box is not None:
                share = (max(0.0, min(pixel + 1.0, box[2]) - max(float(pixel), box[0])) *
                         max(0.0, min(row + 1.0, box[3]) - max(float(row), box[1])))
            if share == 0.0:
                continue
            inside = sum(1 for distance in far if distance <= half)
            if any(abs(distance - half) < margin for distance in far) or 0 < inside < len(far) or (
                    share < 1.0 and inside > 0):
                self.sure[row][pixel] = False
            elif inside:
                self.gray[row][pixel] += (stroke["paint"][1] - self.gray[row][pixel]) * solid
                self.stroked += 1


def stroke_parts(element: dict) -> list[tuple[list, bool]]:
    """The parts of a shape's outline in its own space, flattened finely, and whether each part is closed."""
    kind, what = element["outlines"]
    if kind == "points":
        return [(list(points), element["name"] != "polyline") for points in what]
    parts: list[tuple[list, bool]] = []
    current = start = (0.0, 0.0)
    for command in reference_commands(what):
        if command[0] == "M":
            current = start = command[1:3]
            parts.append(([current], False))
        elif command[0] == "Z":
            parts[-1] = (parts[-1][0], True)
            current = start
        else:
            curve = curve_of(command, current)
            if curve is not None:
                parts[-1][0].extend(traced(curve, IDENTITY)[1:])
            current = command[-2:]
    return parts


def from_line(point: tuple, a: tuple, b: tuple) -> float:
    """The distance from a point to the segment from `a` to `b`, which may be a single point."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    length = dx * dx + dy * dy
    along = 0.0 if length == 0 else max(0.0, min(1.0, ((point[0] - a[0]) * dx + (point[1] - a[1]) * dy) / length))
    return math.hypot(point[0] - a[0] - along * dx, point[1] - a[1] - along * dy)


def shade_of(gradient: dict, matrix: tuple, bounds: tuple | None, view: tuple):
    """A function that returns a gradient's gray and opacity at any point of the picture, for a shape drawn by
    `matrix` whose bounding box is `bounds`; or None, if the gradient draws nothing for the shape."""
    stops = gradient["stops"] or []
    if not stops:
        return None
    ends = gradient["set"]
    if gradient["user"]:
        start = (ends.get("x1", ("", 0.0))[1], ends.get("y1", ("", 0.0))[1])
        stop = (ends.get("x2", ("", view[0]))[1], ends.get("y2", ("", 0.0))[1])
        if "x2" not in ends:
            stop = (view[0], stop[1])  # 100% of the viewport.
        space = IDENTITY
    else:
        start = (ends.get("x1", ("", 0.0))[1], ends.get("y1", ("", 0.0))[1])
        stop = (ends.get("x2", ("", 1.0))[1], ends.get("y2", ("", 0.0))[1])
        width, height = bounds[2] - bounds[0], bounds[3] - bounds[1]
        if width <= 0 or height <= 0:
            return None
        space = (width, 0.0, 0.0, height, bounds[0], bounds[1])
    whole = multiplied(multiplied(matrix, space), gradient["transform"][1] if gradient["transform"] else IDENTITY)
    back = inverted(whole)
    run = (stop[0] - start[0], stop[1] - start[1])
    length = run[0] ** 2 + run[1] ** 2

    def at(place: float) -> tuple[float, float]:
        if place <= stops[0][0]:
            return stops[0][2], stops[0][3]
        for (one, _, gray_one, solid_one), (other, _, gray_other, solid_other) in zip(stops, stops[1:]):
            if place <= other:
                part = 0.0 if other == one else (place - one) / (other - one)
                return gray_one + (gray_other - gray_one) * part, solid_one + (solid_other - solid_one) * part
        return stops[-1][2], stops[-1][3]

    def shade(x: float, y: float) -> tuple[float, float]:
        if length == 0 or back is None:
            return at(1.0)
        point = moved((x, y), back)
        place = ((point[0] - start[0]) * run[0] + (point[1] - start[1]) * run[1]) / length
        if gradient["spread"] == "reflect":
            place = math.fmod(abs(place), 2.0)
            place = 2.0 - place if place > 1.0 else place
        elif gradient["spread"] == "repeat":
            place = place - math.floor(place)
        return at(min(max(place, 0.0), 1.0))

    return shade


def picture_of(drawing: dict, width: int, height: int) -> Picture:
    picture = Picture(width, height)
    picture.sheet = drawing.get("sheet", [])
    space = (0.0, 0.0, float(width), float(height))
    if "box" in drawing:
        matrix = fitted(drawing["box"], space, drawing.get("fit"))
    else:
        matrix = (width / drawing["across"], 0.0, 0.0, height / drawing["down"], 0.0, 0.0)
    view = (float(drawing["box"][2]), float(drawing["box"][3])) if "box" in drawing else (drawing["across"], drawing["down"])
    picture.draw(drawing, matrix, {"fill": 0.0, "fill-opacity": 1.0, "opacity": 1.0, "fill-rule": "nonzero", "hidden": False,
                                   "view": view})
    picture.left_out |= {name for _, name in drawing["extras"] if name}
    return picture


# ---- bn-svg ----

SUMMARY = re.compile(rb"a drawing of (\S+) by (\S+), as (\d+) by (\d+) in (\d+) strips? of (\d+) rows: (\d+) elements, "
                     rb"(\d+) shapes filled, (\d+) stroked, (\d+) commands, (\d+) lines in all, (\d+) bytes of cells")


def draw(tool: str, work: Path, file: str | bytes, *options: str):
    """Runs bn-svg on a file. Returns its exit status and output, its summary, what it left out, and the pixels."""
    (work / "drawing.svg").write_bytes(file.encode("utf-8") if isinstance(file, str) else file)
    out = work / "picture.pgm"
    out.unlink(missing_ok=True)
    result = subprocess.run([tool, "draw", str(work / "drawing.svg"), "--out", str(out), *options], capture_output=True,
                            check=False)
    summary = SUMMARY.search(result.stderr)
    left = re.search(rb"left out, or not drawn as written: (.*)", result.stderr)
    left_out = set(left.group(1).decode().split(", ")) if left else set()
    pixels = None
    if out.exists() and summary:
        written_out = out.read_bytes()
        header = b"P5\n%d %d\n255\n" % (int(summary.group(3)), int(summary.group(4)))
        expect(written_out.startswith(header) and len(written_out) == len(header) + int(summary.group(3)) * int(summary.group(4)),
               f"the picture bn-svg wrote does not match the size it reports: {result.stderr!r}")
        pixels = written_out[len(header):]
    return result, summary, left_out, pixels


def check_drawing(tool: str, work: Path, rng: random.Random, number_of: int, sheet_inside: bool = False,
                  long_data: bool = False) -> tuple:
    """Checks one drawing. Returns how many of its pixels the test compared, how many it left out, the largest
    difference, and how much the drawing exercised what the test is for: uses, pixels with something clipped, pixels
    with something showing beyond the edges of an `svg` that allows it, `svg` elements that are rotated or skewed,
    shapes styled by a sheet, pixels of gradients, pixels of strokes, and shapes styled by a sheet inside `defs`.
    With `sheet_inside`, a drawing that has both a sheet and a `defs` puts the sheet inside the `defs`. With
    `long_data`, the file writes path data at a length that bn-svg holds in its memory for definitions, and a gradient
    before the one it inherits from."""
    drawing = a_drawing(rng, sheet_inside, base_last=long_data)
    file = (("<?xml version='1.0' encoding='UTF-8'?>\n" if number_of % 2 else "")
            + written(rng, drawing, long_data=long_data))
    width, height = rng.randrange(30, 49), rng.randrange(24, 37)
    # bn-svg flattens curves finely, so that the comparison tests where things are placed and how they are painted.
    options = ["--width", str(width), "--height", str(height), "--tolerance", "0.02"]
    result, summary, left_out, drawn = draw(tool, work, file, *options)
    expect(result.returncode == 0 and drawn is not None,
           f"{file}\nbn-svg exited with {result.returncode}: {result.stderr!r}")
    for more in (["--rows", "5"], ["--pieces", "7"], ["--rows", "1", "--pieces", "1"]):
        _, _, left_again, again = draw(tool, work, file, *options, *more)
        expect(again == drawn and left_again == left_out,
               f"{file}\nbn-svg draws a different picture, or leaves out different things, with {more}")

    picture = picture_of(drawing, width, height)
    if picture.doubtful:
        return 0, 0, 0.0, (0, 0, 0, 0, 0, 0, 0, 0)
    expect(left_out == picture.left_out,
           f"{file}\nbn-svg reports that it left out {sorted(left_out)}, expected {sorted(picture.left_out)}")
    expect(int(summary.group(8)) == picture.shapes, f"{file}\nbn-svg filled {int(summary.group(8))} shapes of {picture.shapes}")
    expect(int(summary.group(9)) == picture.strokes, f"{file}\nbn-svg stroked {int(summary.group(9))} shapes of {picture.strokes}")
    compared, unsure, worst, total = 0, 0, 0.0, 0.0
    for row in range(height):
        for pixel in range(width):
            if not picture.sure[row][pixel]:
                unsure += 1
                continue
            apart = abs(drawn[row * width + pixel] - picture.gray[row][pixel]) / 255
            expect(apart <= 0.06, f"{file}\nthe pixel at {pixel},{row} is {drawn[row * width + pixel]}, expected "
                                  f"{picture.gray[row][pixel]:.1f}")
            compared += 1
            worst = max(worst, apart)
            total += apart
    expect(total / max(compared, 1) <= 0.004,
           f"{file}\nthe pixels differ by {total / max(compared, 1):.4f} of the way from black to white on average")
    return compared, unsure, worst, (picture.uses, picture.cut, picture.uncut, picture.turned, picture.styled, picture.graded,
                                     picture.stroked, picture.styled if drawing.get("sheet_inside") else 0)


def check_the_tool(tool: str, work: Path) -> None:
    """Checks what `bn-svg draw` does with a size, with a file that has an error, and with what it cannot do."""
    square = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 30 20'><rect x='3' y='2' width='6' height='4' fill='#808080'/></svg>"

    def gray_at(pixels: bytes, width: int, x: int, y: int) -> int:
        return pixels[y * width + x]

    # By default the picture has the size the drawing specifies; given a width or a height, it keeps its aspect ratio.
    for options, size in (([], (30, 20)), (["--width", "60"], (60, 40)), (["--height", "10"], (15, 10)),
                          (["--width", "60", "--height", "60"], (60, 60))):
        result, summary, left_out, pixels = draw(tool, work, square, *options)
        expect(result.returncode == 0 and summary and (int(summary.group(3)), int(summary.group(4))) == size and not left_out,
               f"a drawing of 30 by 20 with {options}: {result.stderr!r}")
        scale = size[0] / 30
        middle_x, middle_y = int(6 * scale), int(4 * scale) + (10 if size == (60, 60) else 0)
        expect(gray_at(pixels, size[0], middle_x, middle_y) == 128 and gray_at(pixels, size[0], 0, 0) == 255,
               f"a drawing of 30 by 20 with {options}: the square is not where it should be")
    result, summary, _, _ = draw(tool, work, "<svg width='2.5in' height='10.25'/>")
    expect(result.returncode == 0 and summary.group(1, 2, 3, 4) == (b"240", b"10.25", b"240", b"11"),
           f"a drawing of two and a half inches: {result.stderr!r}")
    result, summary, _, _ = draw(tool, work, square, "--rows", "7")
    expect(summary.group(5, 6) == (b"3", b"7") and int(summary.group(12)) == (30 + 2) * 7 * 2, f"strips of 7 rows: {result.stderr!r}")

    # A file that is not a drawing, and files with an error partway through: bn-svg draws everything before it.
    for file, said in ((b"", b"not svg"), (b"<html><svg/></html>", b"not svg"), (b"\x89PNG\r\n", b"not svg")):
        result, _, _, _ = draw(tool, work, file)
        expect(result.returncode == 1 and said in result.stderr,
               f"{file!r}: bn-svg exited with {result.returncode}: {result.stderr!r}")
    over = "<rect width='30' height='20'/>"
    result, _, _, pixels = draw(tool, work, square.replace("</svg>", over + "<<</svg>"))
    wrong_at = square.index("</svg>") + len(over) + 1  # The second `<`, which cannot follow the first.
    expect(result.returncode == 1 and f"malformed at byte {wrong_at}\n".encode() in result.stderr
           and gray_at(pixels, 30, 5, 3) == 0 and gray_at(pixels, 30, 20, 15) == 0, f"malformed tags: {result.stderr!r}")
    result, _, _, pixels = draw(tool, work, square.replace("</svg>", "<g><rect x='20' width='5' height='5'/>"))
    expect(result.returncode == 1 and b"truncated" in result.stderr and gray_at(pixels, 30, 5, 3) == 128
           and gray_at(pixels, 30, 22, 2) == 0, f"a truncated file: {result.stderr!r}")
    result, _, _, pixels = draw(tool, work, square.replace("</svg>", "<path d='M20 0h5v5h-5z'/>"))
    expect(result.returncode == 1 and b"truncated" in result.stderr and gray_at(pixels, 30, 22, 2) == 0,
           f"a file that ends right after a shape's tag: {result.stderr!r}")
    result, _, _, _ = draw(tool, work, "<svg width='0' height='5'/>")
    expect(result.returncode == 1 and b"no size" in result.stderr, f"a drawing of no size: {result.stderr!r}")
    result, _, _, _ = draw(tool, work, "<svg width='20000' height='5'/>")
    expect(result.returncode == 1 and b"too large" in result.stderr, f"a drawing too large: {result.stderr!r}")

    # bn-svg keeps what a file defines and uses in the memory given for definitions, and reports how much. With
    # too little memory, it does not draw what did not fit, and reports that.
    defined = square.replace("</svg>", "<defs><rect id='dot' width='4' height='4'/></defs><use href='#dot' x='20' y='10'/></svg>")
    result, _, left_out, pixels = draw(tool, work, defined)
    kept = len("<rect id='dot' width='4' height='4'/></defs>")
    expect(result.returncode == 0 and not left_out and gray_at(pixels, 30, 22, 12) == 0
           and f"definitions: {kept} bytes stored of 32768, and {kept - len('</defs>')} read again in a strip\n".encode()
           in result.stderr, f"something defined and used: {result.stderr!r}")
    result, _, left_out, pixels = draw(tool, work, defined, "--definitions", "30")
    expect(result.returncode == 0 and left_out == {"definitions that did not fit", "a use of an undefined element"}
           and gray_at(pixels, 30, 22, 12) == 255 and gray_at(pixels, 30, 5, 3) == 128
           and b"definitions: 30 bytes stored of 30, and 0 read again in a strip\n" in result.stderr,
           f"too little memory for the definitions: {result.stderr!r}")
    result, _, _, pixels = draw(tool, work, defined, "--definitions", str(kept + 8), "--rows", "3", "--pieces", "5")
    expect(result.returncode == 0 and gray_at(pixels, 30, 22, 12) == 0, f"just enough memory for the definitions: {result.stderr!r}")

    # bn-svg reports what it leaves out, and draws the rest.
    result, _, left_out, pixels = draw(tool, work, square.replace("</svg>", "<text>Words</text><path d='M20 0h5v5' stroke='url(#p)' fill='url(#g)'/></svg>"))
    expect(result.returncode == 0 and left_out == {"text", "a stroke", "a paint other than an earlier linear gradient"} and gray_at(pixels, 30, 5, 3) == 128,
           f"things left out: {result.stderr!r}")

    # What it will not do.
    (work / "drawing.svg").write_text(square)
    for options in (["--width", "0"], ["--height", "x"], ["--width", "99999"], ["--rows", "0"], ["--size", "10x10"],
                    ["--transform", "scale(2)"], ["--count"], ["--tolerance", "0"], ["--pieces", "0"], ["--out"],
                    ["--definitions", "x"], ["--definitions", "99999999"], ["--definitions"]):
        result = subprocess.run([tool, "draw", str(work / "drawing.svg"), *options], capture_output=True, check=False)
        expect(result.returncode == 2 and b"usage:" in result.stderr,
               f"bn-svg draw {options}: exited with {result.returncode}")
    result = subprocess.run([tool, "draw", str(work / "not-there.svg")], capture_output=True, check=False)
    expect(result.returncode == 1 and b"cannot read" in result.stderr, f"a missing file: {result.stderr!r}")
    result = subprocess.run([tool, "draw", str(work / "drawing.svg"), "--out", str(work / "no" / "p.pgm")],
                            capture_output=True, check=False)
    expect(result.returncode == 1 and b"cannot write" in result.stderr,
           f"an output folder that does not exist: {result.stderr!r}")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        check_the_tool(tool, work)
        rng = random.Random(20261116)
        drawings, compared, unsure, worst = 0, 0, 0, 0.0
        uses, cut, uncut, turned, styled, graded, stroked, from_inside = 0, 0, 0, 0, 0, 0, 0, 0
        # Forty drawings, twenty more in which the sheet is inside `defs` wherever a drawing has both, and twenty with
        # long path data.
        inside_rng = random.Random(20261125)
        long_rng = random.Random(20261231)
        for number_of in range(80):
            one, left, apart, had = (check_drawing(tool, work, rng, number_of) if number_of < 40 else
                                     check_drawing(tool, work, inside_rng, number_of, sheet_inside=True) if number_of < 60 else
                                     check_drawing(tool, work, long_rng, number_of, long_data=True))
            drawings, compared, unsure, worst = drawings + (1 if one else 0), compared + one, unsure + left, max(worst, apart)
            uses, cut, uncut, turned = uses + had[0], cut + had[1], uncut + had[2], turned + had[3]
            styled, graded, stroked, from_inside = styled + had[4], graded + had[5], stroked + had[6], from_inside + had[7]
        expect(unsure * 5 < compared, f"{unsure} pixels of {compared + unsure} could not be compared: the test is at fault")
        expect(drawings >= 30 and uses >= 30 and cut >= 300 and uncut >= 100 and turned >= 2 and styled >= 30
               and graded >= 1000 and stroked >= 300 and from_inside >= 10,
               f"{drawings} drawings with {uses} uses, {cut} pixels cut off, {uncut} showing beyond an svg's edges, "
               f"{turned} svg elements rotated or skewed, {styled} shapes styled by a sheet, {from_inside} of them "
               f"by one inside defs, {graded} pixels of gradients and {stroked} of strokes: too few for the test to "
               "mean much")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"{drawings} drawings, {compared} pixels, {uses} uses, {cut} pixels with something cut off, {styled} shapes "
          f"styled by a sheet, {from_inside} of them by one inside defs, {graded} pixels of gradients, {stroked} of "
          f"strokes: what bn-svg draws "
          f"agrees with the picture each drawing should make to within {worst:.3f} of the way from black to white, and is "
          f"the same in any strips and pieces")
    return 0


if __name__ == "__main__":
    sys.exit(main())
