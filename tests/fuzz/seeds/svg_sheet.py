"""The seeds of the fuzz target svg_sheet (tests/fuzz/svg_sheet_fuzz.cpp).

Its input: byte 0 (how the sheet is split), then a style sheet.
"""

from __future__ import annotations

from .registry import write


INKSCAPE_SHEET = (b"\n\t.st0{fill:#1D1D1B;}\n\t.st1{fill:none;stroke:#1D1D1B;stroke-width:0.5;stroke-miterlimit:10;}\n"
                  b"\t.st2{font-family:'MyriadPro-Regular';}\n\t.st3{font-size:12px;letter-spacing:1;}\n"
                  b"\tpath , rect{fill-opacity:.5}\n")


def make() -> None:

    def seed(name: str, piece: int, sheet: bytes) -> None:
        write("svg_sheet", name, bytes([piece]) + sheet)

    seed("a-sheet", 7, INKSCAPE_SHEET)
    seed("a-sheet-a-byte-at-a-time", 0, INKSCAPE_SHEET)
    seed("comments-and-marks", 2, b"<!-- /* a { fill: red } */ .a /**/ { fill : /* x */ blue } --> /")
    seed("strings-and-brackets", 3, b".a{font-family:\"x;}\\\"y\";fill:url(a;b);stroke:'}'}.b{fill:url(#g) #000}")
    seed("selectors-it-does-not-read", 4, b"g path{fill:red}#i{fill:red}.a.b,.c{fill:red}*{fill:red}[x]{}.d:hover{}.e{fill:blue}")
    seed("at-rules", 5, b"@import url(x.css);@media print { .a { fill: red } @page {} } .b{fill:blue}@font-face{src:'}'}")
    seed("blocks-and-mistakes-inside-a-rule", 1, b".a{fill;stroke:{x};:red;fill:blue;{q:1}opacity:1;;}}.b{FILL:RED}")
    seed("too-long", 6, b"." + b"n" * 130 + b"{fill:red}.a{fill:" + b"v" * 200 + b";stroke:red;" + b"p" * 40 + b":1}")
    seed("cut-short", 2, b".a{fill:red}.b{stroke:'none")
    seed("comments-between-words", 0, b"re/**/ct{fill:black}rect{fi/**/ll:white;display:inline/**/flex;overflow:visible/**/hidden}")
    seed("comments-in-selectors", 1, b"<!--/**/./**/a/* b */,/**/rect/**/{fill:white}.a/**/.b{fill:black}a/**/1{fill:red}")
    seed("declarations-alone", 3, b"fill:red;x:{a;b:{c}'}'}stroke: url(#g;) /* ; */ blue ;opacity:1/}.a{fill:none}")
    seed("nothing", 0, b"")
