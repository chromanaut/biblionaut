"""The seeds of the fuzz target svg_values (tests/fuzz/svg_values_fuzz.cpp).

Its input: byte 0 (the kind of value to read the text as), eight bytes for a box
and the space for it, then the text.
"""

from __future__ import annotations

import struct

from .registry import write


def make() -> None:
    # A box of 100 by 50 units that begins at (75, -37.5), and a space of 600 by
    # 300 pixels that begins at (6, 9).
    numbers = struct.pack("<bbBBbbBB", 2, -1, 99, 49, 2, 3, 199, 99)

    # A box whose shape differs from its space's, so that its placement has an
    # effect: 40 steps by 120 into 200 by 50.
    tall = struct.pack("<bbBBbbBB", -3, 4, 39, 119, -2, 1, 199, 49)

    def seed(name: str, reading: int, text: str, box: bytes = numbers) -> None:
        write("svg_values", name, bytes([reading]) + box + text.encode())

    for index, text in enumerate(["12", "1.5px", "50%", "2em", "1e2pt", "-4.25mm", "3PC", "9999999in",
                                  "99999999999e-9", "1234567890123456789012e-20px",
                                  "0.0000000000001e14", "000.00000000000001073741824e23mm",
                                  "1e-99999999999999999999"]):
        seed(f"a-length-{index}", 0, text)
    for index, text in enumerate(["5, 3", "1 2 3 4 5 6 7 8", "4 -2,1e2% 3mm", "1,,2", "1 2 3 4 5 6 7 8 9"]):
        seed(f"a-list-of-lengths-{index}", 0, text)
    for index, text in enumerate(["#abc", "#A1b2C3", "#ff000080", "rgb(255, 0, 0)", "rgba(10% 20% 30% / 50%)", "Black",
                                  "transparent", "rgb(300,-5,1e1)", "SteelBlue", "lightgoldenrodyellow", "rebeccapurple",
                                  "hsl(0, 100%, 50%)"]):
        seed(f"a-colour-{index}", 1, text)
    for index, text in enumerate(["none", "currentColor", "inherit", "url(#gradient) #fff", "url(#gradient)",
                                  "url( '#a' ) none", " grey ", "url(#gradient) bogus", "url(#gradient"]):
        seed(f"a-paint-{index}", 2, text)
    for index, text in enumerate(["0.5", "50%", "2", "-1"]):
        seed(f"an-opacity-{index}", 3, text)
    for index, text in enumerate(["0 0 100 50", "-1.5,2 , 3.25\n4e1", "0 0 10-5"]):
        seed(f"a-view-box-{index}", 4, text)
    for index, text in enumerate(["xMidYMid meet", "xMinYMax slice", "none", "defer xMaxYMin", "xMaxYMid"]):
        seed(f"a-fitting-{index}", 5, text)
        seed(f"a-fitting-of-a-tall-box-{index}", 5, text, tall)
    seed("a-fitting-of-a-tall-box-to-cover-its-space", 5, "xMidYMid slice", tall)
    for index, text in enumerate(["translate(10 20) scale(2) rotate(30 5 5)", "skewX(10),skewY(-5) matrix(1 0 0 1 3 4)",
                                  "scale(2047) translate(9e9)", "", "rotate(bad)"]):
        seed(f"a-transform-{index}", 6, text)
    for index, text in enumerate(["12", "none", "#fff", "xMidYMid", "0 0 1 1", "scale(2)", " "]):
        seed(f"read-every-way-{index}", 7, text)
