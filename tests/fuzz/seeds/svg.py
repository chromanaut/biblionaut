"""The seeds of the fuzz target svg (tests/fuzz/svg_fuzz.cpp).

Its input: bytes 0 and 1 (how the target splits the file and the picture, and
how much memory there is for the file's definitions), then a file.
"""

from __future__ import annotations

from .registry import write
from .texts import DRAWING, LONG_DATA


# Everything that the renderer leaves out of a drawing, and has to report.
LEFT_OUT = b"""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="40" height="24">
<defs><linearGradient id="g"><stop offset="0" stop-color="#000"/></linearGradient>
<clipPath id="c"><rect width="9" height="9"/></clipPath><path id="p" d="M0 0h5v5z"/></defs>
<style>rect { fill: #333 } .a { stroke: red }</style>
<use xlink:href="#p" x="3" y="3"/><image href="picture.png" width="9" height="9"/>
<text x="2" y="20">Words <tspan>and more</tspan></text>
<rect width="8" height="8" stroke="#000" stroke-width="2" fill="url(#g) #666" clip-path="url(#c)"/>
<line x1="0" y1="0" x2="40" y2="24" stroke="black"/>
<g opacity=".5" mask="url(#m)" filter="url(#f)"><path d="M10 10h8v8z" marker-end="url(#k)"/></g>
<switch><foreignObject width="9" height="9"><p>Words</p></foreignObject><rect x="20" width="4" height="4"/></switch>
<rect x="30" width="4" height="4"><animate attributeName="x" to="9"/></rect><blink/><rect width="four" height="4"/>
</svg>
"""


DEFINED_BODY = (b"<defs><path id='MJMAIN-31' d='M6 2l3-1v10h3v1H5v-1h3V3L6 4z'/>"
                b"<path id=\"MJMATHI-78\" d='M2 6c1-2 3-2 4 0l1 2 2-2c1-1 2 0 1 1l-3 2 1 3c1 2 2 1 3 0l1 1c-2 2-4 2-5 0l-1-2"
                b"-2 2c-1 1-2 0-1-1l3-2-1-3c-1-1-2-1-3 0z'/>\n"
                b"<g id='frac' fill='#333'><use xlink:href='#MJMAIN-31' x='4'/><rect y='13' width='20' height='1'/>"
                b"<use xlink:href='#MJMATHI-78' x='3' y='13' fill='#777'/></g></defs>\n"
                b"<g transform='translate(1 0)'><use xlink:href='#frac'/></g>\n"
                b"<use href='#frac' transform='translate(22 2) scale(.75)' fill='#999' fill-opacity='.8'/>"
                b"<use href='#MJMATHI-78' x='26' y='12' style='fill:#222'></use>")


DEFINED = (b"<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='40' height='24'>"
           + DEFINED_BODY + b"</svg>")


def make() -> None:

    def seed(name: str, file: bytes, piece: int = 0, rows: int = 0, size: int = 0, tolerance: int = 0,
             room: int = 0, turn: int = 0, thinnest: int = 0) -> None:
        write("svg", name, bytes([piece | (rows << 3) | (size << 6),
                                  tolerance | (room << 2) | (turn << 5) | (thinnest << 7)]) + file)

    def drawing(body: bytes, attributes: bytes = b"width='40' height='24'") -> bytes:
        return b"<svg xmlns='http://www.w3.org/2000/svg' " + attributes + b">" + body + b"</svg>"

    seed("a-drawing", DRAWING)
    seed("a-drawing-a-byte-at-a-time-in-strips-of-one-row", DRAWING, piece=1, rows=1)
    seed("a-drawing-in-a-tall-picture", DRAWING, piece=4, rows=4, size=1, tolerance=1)
    seed("a-drawing-in-a-picture-of-seven-by-five", DRAWING, piece=5, rows=2, size=2, tolerance=2)
    seed("a-drawing-in-a-large-picture", DRAWING, piece=6, rows=6, size=3, tolerance=3)
    seed("what-is-left-out", LEFT_OUT, piece=3, rows=3)
    seed("long-path-data", drawing(b"<path fill='#333' d='" + LONG_DATA + b"'/>"), piece=5, rows=2)
    seed("long-path-data-with-its-transform-after-it",
         drawing(b"<path d='" + LONG_DATA + b"' transform='translate(2 -3)'/><rect width='4' height='4'/>"), piece=6, rows=5)
    seed("short-path-data-with-its-transform-after-it",
         drawing(b"<path d='M0 0h8v8h-8z' fill='#555' transform='translate(12 6) rotate(20)'/>"), piece=2, rows=1)
    seed("long-points", drawing(b"<polygon points='" + b"1,1 30,2 16,20 " * 60 + b"' fill-rule='evenodd'/>"), piece=4, rows=7)
    seed("groups-nested-too-deep", drawing(b"<g>" * 40 + b"<rect width='9' height='9'/>" + b"</g>" * 40 + b"<circle r='6'/>"), rows=4)
    seed("an-svg-inside-another",
         drawing(b"<svg x='4' y='3' width='30' height='16' viewBox='-5 0 20 10' preserveAspectRatio='xMaxYMin slice'>"
                 b"<rect width='50%' height='100%'/><svg width='5' height='5'><circle cx='50%' cy='50%' r='40%'/></svg></svg>"),
         piece=3, rows=2)
    seed("lengths-in-every-unit",
         drawing(b"<rect x='1mm' y='.1cm' width='.25in' height='9pt' rx='1pc' ry='.2em'/><circle cx='50%' cy='3ex' r='10%'/>",
                 b"width='1in' height='48pt' viewBox='0 0 96 64' preserveAspectRatio='xMinYMax meet'"), piece=4, size=3)
    seed("paint-every-way",
         drawing(b"<g fill='#888' color='#333' fill-opacity='.5' style='fill-rule:evenodd;opacity:.8'>"
                 b"<path d='M2 2h20v20h-20zM6 6h12v12h-12z' fill='currentColor'/>"
                 b"<rect x='20' width='16' height='16' style=' fill : rgba(0,0,0,.5) !important ; fill-opacity: 75% ;'/>"
                 b"<circle cx='30' cy='12' r='8' fill='inherit' visibility='hidden'/></g>"), piece=2, rows=5)
    seed("no-view-box-and-no-size", drawing(b"<rect width='150' height='75'/>", b""), rows=3)
    seed("a-view-box-of-no-size", drawing(b"<rect width='9' height='9'/>", b"viewBox='0 0 0 10'"))
    seed("a-view-box-too-small-to-fit",
         drawing(b"<rect width='1' height='1'/><svg width='9' viewBox='0 0 .001 .001'><circle r='1'/></svg>",
                 b"viewBox='0 0 .01 .01'"), piece=3, rows=2)
    seed("numbers-too-large", drawing(b"<path d='M0 0h99999999v9e9H-9e9z' transform='scale(2047)'/>"
                                      b"<rect x='-9e9' y='9e9' width='9e9' height='9e9' rx='9e9'/><circle r='9e9'/>",
                                      b"viewBox='-9e9 9e9 9e9 9e9'"), piece=4, rows=1)
    seed("not-a-drawing", b"<html><body><svg><rect width='9' height='9'/></svg></body></html>")
    seed("cut-short-inside-an-outline", DRAWING[: DRAWING.index(b"h28v16") + 3], piece=3, rows=3)
    # Cut short while the renderer is busy: inside path data that is too long to
    # hold, some of which the filler already has, and inside elements that the
    # renderer skips.
    seed("cut-short-inside-long-path-data",
         drawing(b"<rect width='4' height='4'/><path fill='#333' d='" + LONG_DATA)[:900], piece=5, rows=2)
    seed("cut-short-inside-what-is-passed-over",
         drawing(b"<rect width='9' height='9'/><defs><g><symbol><path d='M0 0h9v9z'/>")[:-6], piece=2, rows=2)
    seed("tags-that-go-wrong", drawing(b"<rect width='9' height='9'/><<<"), piece=1)
    seed("more-after-the-drawing", drawing(b"<rect width='9' height='9'/>") + b"<rect width='40' height='24'/><svg/>")

    # Definitions that the file uses elsewhere, and content that a nested svg
    # clips.
    seed("things-defined-and-used", DEFINED)
    seed("things-defined-and-used-a-byte-at-a-time-in-strips-of-one-row", DEFINED, piece=1, rows=1)
    seed("things-defined-and-used-in-a-large-picture", DEFINED, piece=4, rows=5, size=3, tolerance=1)
    # With no memory for the definitions, and with too little memory for some or
    # all of them.
    for room, name in ((1, "no"), (2, "24-bytes-of"), (3, "96-bytes-of"), (4, "300-bytes-of"), (5, "1024-bytes-of")):
        seed(f"things-defined-and-used-with-{name}-room", DEFINED, piece=3 + room % 3, rows=room, room=room)
    # In 24 bytes, the first definition occupies 22. That leaves fewer than the
    # eight bytes that record its place.
    seed("room-for-something-and-not-for-where-it-is",
         drawing(b"<defs><path id='first-one'/><rect id='b' width='4' height='4'/></defs><use href='#first-one'/><use href='#b'/>"),
         piece=2, rows=2, room=2)
    seed("long-path-data-defined-and-used-twice",
         drawing(b"<defs><path id='long' d='" + LONG_DATA + b"'/></defs><use href='#long' fill='#555'/>"
                 b"<use href='#long' transform='translate(40 24) rotate(180)' fill-opacity='.5'/>"), piece=6, rows=3)
    seed("something-that-uses-itself",
         drawing(b"<defs><g id='a'><rect width='3' height='3'/><use href='#a' x='4' y='2'/></g></defs><use href='#a'/>"),
         piece=2, rows=4)
    seed("things-that-use-things-that-use-things",
         drawing(b"<defs><rect id='u0' width='2' height='1'/>"
                 + b"".join(b"<g id='u%d'>" % level + b"".join(b"<use href='#u%d' x='%d' y='%d'/>" % (level - 1, 3 * step, step)
                                                               for step in range(6)) + b"</g>" for level in range(1, 6))
                 + b"</defs><use href='#u5'/><use href='#u3' y='12'/>"), piece=5, rows=6)
    seed("a-symbol-and-an-svg-used",
         drawing(b"<defs><symbol id='s' viewBox='0 0 10 10'><circle cx='5' cy='5' r='7'/></symbol>"
                 b"<svg id='v' width='6' height='6' viewBox='0 0 2 2'><rect width='3' height='1'/></svg></defs>"
                 b"<use href='#s' x='2' y='2' width='12' height='8'/><use href='#s' x='20'/>"
                 b"<use href='#v' x='18' y='14'/><use href='#v' y='14' width='16' height='9'/><symbol><rect width='40' height='24'/></symbol>"),
         piece=4, rows=2)
    seed("an-svg-that-cuts-off-what-is-in-it",
         drawing(b"<svg x='4.5' y='3.25' width='20' height='10'><circle cx='10' cy='5' r='11' fill='#444'/>"
                 b"<svg x='12' y='-3' width='20' height='9' overflow='hidden'><rect x='-9' y='-9' width='99' height='99' fill='#999'/></svg>"
                 b"<svg x='2' y='6' width='5' height='9' overflow='visible'><rect x='-1' width='9' height='9'/></svg></svg>"
                 b"<g transform='translate(30 14) rotate(30)'><svg width='6' height='6'><rect x='-3' y='-3' width='12' height='12'/></svg></g>"
                 b"<g transform='translate(40 0) scale(-1 1)'><svg x='1' y='18' width='7' height='5' style='overflow: auto'>"
                 b"<circle r='9'/></svg></g>"), piece=3, rows=3)
    seed("uses-that-find-nothing",
         drawing(b"<use href='#later'/><defs><rect id='later' width='4' height='4'/><rect id='&#97;' width='4' height='4'/>"
                 b"<rect id=\"a'b\" width='4' height='4'/><rect id='' width='4' height='4'/><rect id='aa' id='b' width='4' height='4'/>"
                 b"</defs><rect id='out' width='4' height='4'/><use/><use href=''/><use href='#'/><use href='later'/>"
                 b"<use href='#a'/><use href='#b'/><use href='#out'/><use href='" + b"#" + b"n" * 80 + b"'/>"
                 b"<use href='#later' x='10'><rect width='40' height='24'/><use href='#later' y='10'/></use>"
                 b"<use href='#aa' x='20' display='none'/><use href='#aa' x='20' y='10' opacity='.5' visibility='hidden'/>"),
         piece=2, rows=5)
    seed("cut-short-inside-what-is-defined",
         drawing(b"<rect width='9' height='9'/><defs><g id='a'><path id='b' d='M0 0h9v9z'/><rect id='c' width='5'")[:-6],
         piece=3, rows=2)
    seed("cut-short-as-something-is-used",
         drawing(b"<defs><g id='a'><path d='M0 0h9v9z'/><rect y='10' width='5' height='5'/></g></defs><use href='#a'/>")[:-6],
         piece=1, rows=3)
    seed("tags-that-go-wrong-inside-what-is-defined",
         drawing(b"<defs><rect id='a' width='9' height='9'/><g id='b'><<</g></defs><use href='#a'/>"), piece=4, rows=1)

    # The engine would take a long time to reach these by mutating bytes,
    # because each needs several tags that agree with one another.
    dot = b"<defs><rect id='dot' width='3' height='2'/></defs>"
    seed("groups-inside-what-is-used",
         drawing(b"<defs><g id='a'><g fill='#555'><g><rect width='3' height='3'/></g><circle cx='8' cy='4' r='3'/></g>"
                 b"<g><title>Nothing</title></g><a><rect y='6' width='5' height='2'/></a></g></defs>"
                 b"<use href='#a'/><use href='#a' x='14' y='9' fill='#999'/>"), piece=2, rows=3)
    seed("a-use-that-names-a-use",
         drawing(b"<defs><rect id='dot' width='3' height='2'/><use id='right' href='#dot' x='10'/>"
                 b"<use id='down' href='#right' y='8'><desc>Down</desc></use></defs>"
                 b"<use href='#right'/><use href='#down' fill='#666'/><use href='#down' x='20' y='4'/>"), piece=3, rows=2)
    seed("something-used-at-every-depth-of-groups",
         drawing(dot + b"".join(b"<g><use href='#dot' x='%d' y='%d'/>" % (depth, depth % 20) for depth in range(36))
                 + b"</g>" * 36 + b"<use href='#dot' x='36' y='20'/>"), piece=4, rows=4)
    seed("names-inside-names-deeper-than-are-kept",
         drawing(b"<defs>" + b"".join(b"<g id='n%d'>" % depth for depth in range(11)) + b"<rect width='4' height='3'/>"
                 + b"</g>" * 11 + b"</defs><use href='#n0'/><use href='#n7' x='10'/><use href='#n10' x='20'/>"), piece=5, rows=1)
    seed("definitions-inside-what-is-used",
         drawing(b"<defs><g id='a'><defs><rect id='b' x='10' width='2' height='2'/></defs><rect width='4' height='4'/></g>"
                 b"</defs><use href='#a'/><use href='#b' y='6'/><use href='#a' y='12'/><use href='#b' x='20'/>"),
         piece=1, rows=2, room=4)
    seed("inherit-and-none-for-everything",
         drawing(b"<g fill='#777' fill-rule='evenodd' fill-opacity='.5' color='#333' stroke='#000' stroke-width='0' opacity='.9'>"
                 b"<path d='M2 2h20v20h-20zM6 6h12v12h-12z' fill='inherit' fill-rule='inherit' fill-opacity='inherit'"
                 b" color='inherit' visibility='inherit' stroke='inherit' stroke-width='inherit' opacity='inherit'/>"
                 b"<rect x='24' width='9' height='9' style='fill:inherit;fill-rule:inherit;fill-opacity:inherit;color:inherit;"
                 b"visibility:inherit;stroke:inherit;stroke-width:inherit;opacity:inherit;display:inherit;overflow:inherit'/>"
                 b"<g visibility='collapse'><rect y='12' width='9' height='9' visibility='inherit'/></g>"
                 b"<rect x='12' y='12' width='9' height='9' clip-path='none' mask='none' filter='none' marker-start='none'"
                 b" marker-mid='none' marker-end='none' stroke='none' display='inline'/>"
                 b"<rect x='24' y='12' width='9' height='9' style='clip-path:none;mask:none;filter:none;marker:none'/></g>"),
         piece=2, rows=5)
    seed("long-path-data-in-something-that-cannot-be-read",
         drawing(b"<path transform='rotate(' d='" + LONG_DATA + b"'/><path d='" + LONG_DATA + b"' transform='scale('/>"
                 b"<rect width='4' height='4'/>"), piece=6, rows=2)
    seed("an-svg-in-a-group-that-is-slanted",
         drawing(b"<g transform='skewX(30)'><svg x='4' y='4' width='8' height='8'><rect x='-4' y='-4' width='16' height='16'/>"
                 b"</svg></g><g transform='translate(24 0) skewY(20)'><svg width='8' height='8'><circle r='9'/></svg></g>"),
         piece=3, rows=3)
    # A style sheet, and gradients.
    gradients = (b"<defs><linearGradient id='base' x2='0' y2='1'><stop offset='0' stop-color='#000'/>"
                 b"<stop offset='.4' style='stop-color:#888;stop-opacity:.5'/><stop offset='1' stop-color='#fff'/>"
                 b"</linearGradient><linearGradient id='g' xlink:href='#base' x2='1' spreadMethod='reflect'"
                 b" gradientTransform='rotate(20 .5 .5)'/></defs>"
                 b"<linearGradient id='u' gradientUnits='userSpaceOnUse' x1='5' y1='2' x2='30%' y2='20'>"
                 b"<stop offset='0'/><stop offset='1' stop-color='#ccc' stop-opacity='0'/></linearGradient>")
    seed("a-style-sheet", drawing(b"<style><![CDATA[.st0{fill:#444}rect{fill:#999;fill-opacity:.5}.st1,.st2{display:none}]]>"
                                  b"</style><rect width='9' height='9'/><rect x='10' width='9' height='9' class='st0'/>"
                                  b"<g class='st1'><circle cx='30' cy='5' r='5'/></g>"
                                  b"<path class='x st0' d='M2 12h20v10z' style='fill:#000'/>"), piece=3, rows=3)
    seed("a-style-sheet-a-byte-at-a-time", drawing(b"<style>.a{fill:#888}path{fill-opacity:.5}</style>"
                                                    b"<path class='a' d='M2 2h30v20z'/>"), piece=1, rows=1)
    seed("a-style-sheet-after-what-it-styles", drawing(b"<rect class='a' width='9' height='9'/><style>.a{fill:#888}</style>"
                                                        b"<rect class='a' x='10' width='9' height='9'/>"), piece=2)
    seed("a-style-sheet-with-too-little-room", drawing(b"<style>.a{fill:#888}.b{fill:#444}.c{fill:url(#g)}</style>"
                                                        b"<rect class='a' width='9' height='9'/><rect class='b c' x='10' width='9' height='9'/>"),
         piece=4, rows=2, room=2)
    seed("gradients", drawing(gradients + b"<rect x='2' y='2' width='30' height='10' fill='url(#g)'/>"
                              b"<circle cx='20' cy='16' r='7' fill='url(#u)' fill-opacity='.8'/>"
                              b"<path d='M1 23c10-9 20 9 38 0' fill='url(#base)'/>"), piece=5, rows=3)
    seed("gradients-a-byte-at-a-time-in-strips-of-one-row",
         drawing(gradients + b"<g fill='url(#g)'><rect width='40' height='24'/></g>"), piece=1, rows=1)
    seed("gradients-in-a-large-picture", drawing(gradients + b"<style>.g{fill:url(#u)}</style>"
                                                 b"<g transform='skewX(20) scale(1.5 .7)'><rect class='g' width='30' height='30'/></g>"),
         piece=4, rows=5, size=3)
    seed("gradients-that-come-to-nothing",
         drawing(b"<rect width='9' height='9' fill='url(#later)'/><defs><linearGradient id='later'/>"
                 b"<linearGradient id='flat' x2='0'><stop stop-color='#888'/></linearGradient>"
                 b"<linearGradient id='squashed' gradientTransform='scale(0)'><stop/><stop offset='1'/></linearGradient>"
                 b"<radialGradient id='round'><stop/></radialGradient></defs>"
                 b"<rect x='10' width='9' height='9' fill='url(#flat)'/><rect x='20' width='9' height='9' fill='url(#squashed)'/>"
                 b"<rect x='30' width='9' height='9' fill='url(#round) #444'/><rect y='10' width='9' height='0' fill='url(#flat)'/>"
                 b"<path d='M0 20h40' fill='url(#flat)'/>"), piece=3, rows=2)
    seed("sheets-and-gradients-at-their-limits",
         drawing(b"<style>.a{fill:#888" + b";fill-opacity:0.99999999" * 25 + b"}" + b",".join(b".c%d" % n for n in range(40))
                 + b"{fill:#444}</style><linearGradient id='many' spreadMethod='pad' x2='9e9' gradientTransform='scale(2047)'>"
                 + b"".join(b"<stop offset='%d%%' stop-color='currentColor' stop-opacity='lots'/>" % (n * 10) for n in range(10))
                 + b"</linearGradient><rect class='a c3' width='30' height='20' fill='url(#many)'/>"), piece=3, rows=2)
    # Strokes: every join and cap, dashes, shapes that are both stroked and
    # filled, and long path data that the renderer strokes as it arrives.
    strokes = (b"<g fill='none' stroke='#000' stroke-width='2'>"
               b"<path d='M2 2l8 6 8-6' stroke-linejoin='miter' stroke-miterlimit='2'/>"
               b"<path d='M2 10l8 6 8-6' stroke-linejoin='round' stroke-linecap='round'/>"
               b"<path d='M2 18l8 4 8-4' stroke-linejoin='bevel' stroke-linecap='square'/>"
               b"<polyline points='22,2 38,2 22,6 38,6' style='stroke-dasharray:3 1 0 1;stroke-dashoffset:-2'/>"
               b"<line x1='22' y1='10' x2='38' y2='22' stroke-dasharray='1' stroke-linecap='round' stroke-opacity='.5'/>"
               b"<circle cx='30' cy='16' r='4' stroke='#888' stroke-width='10%' fill='#ccc'/>"
               b"<path d='M30 9Z M33 9h0' stroke-linecap='round'/></g>")
    seed("strokes", drawing(strokes), piece=3, rows=3)
    seed("strokes-a-byte-at-a-time-in-strips-of-one-row", drawing(strokes), piece=1, rows=1)
    seed("strokes-stretched-and-turned",
         drawing(b"<g transform='scale(4 1) rotate(10)' stroke='#000' stroke-dasharray='2 1'>" + strokes + b"</g>"),
         piece=4, rows=2, turn=1)
    seed("long-path-data-stroked",
         drawing(b"<path fill='none' stroke='#000' stroke-width='3' stroke-linejoin='round' d='" + LONG_DATA + b"'/>"
                 b"<path stroke='#444' d='" + LONG_DATA + b"'/>"
                 b"<path fill='none' stroke='#000' d='" + LONG_DATA + b"' stroke-width='4'/>"), piece=5, rows=2)
    seed("long-path-data-stroked-by-a-style-sheet",
         drawing(b"<style>.st0{fill:none;stroke:#000;stroke-width:2}path{stroke-linejoin:round}</style>"
                 b"<path class='st0' d='" + LONG_DATA + b"'/><path d='" + LONG_DATA + b"' class='st0'/>"
                 b"<path class='st0' d='" + LONG_DATA + b"' style='stroke-width:3'/>"), piece=5, rows=2)
    seed("hairlines-a-pixel-wide",
         drawing(b"<g stroke='#000' fill='none' stroke-width='.05'><path d='M2 2h36l-30 18'/>"
                 b"<g transform='scale(6 .5)'><line x1='1' y1='40' x2='5' y2='44'/></g>"
                 b"<circle cx='30' cy='14' r='6' stroke-width='3'/></g>"), piece=3, rows=2, thinnest=1)
    seed("hairlines-a-pixel-wide-turned", drawing(strokes), piece=2, rows=3, turn=2, thinnest=1)
    seed("hairlines-in-groups-turned-and-mirrored",
         drawing(b"<g stroke='#000' fill='none'><g transform='rotate(30 20 12)'><path d='M4 12h32' stroke-width='.1'/>"
                 b"<path d='M4 16h32'/></g><g transform='translate(20 12) rotate(-75) scale(-.2 .2)'>"
                 b"<circle r='40'/></g><g transform='matrix(.6 .8 .8 -.6 20 4)'><line x2='12' y2='5'/></g></g>"),
         piece=3, rows=2, thinnest=1)
    seed("dashes-that-meet-where-closed-outlines-begin",
         drawing(b"<g fill='none' stroke='#000' stroke-width='2'>"
                 b"<path d='M4 4h10v8h-10z' stroke-dasharray='14 9' stroke-dashoffset='6'/>"
                 b"<polygon points='20,4 30,4 30,12 20,12' stroke-dasharray='12 8' stroke-linejoin='bevel'"
                 b" stroke-linecap='square'/>"
                 b"<rect x='4' y='14' width='10' height='6' stroke-dasharray='99 1' stroke-linejoin='round'"
                 b" stroke-linecap='round'/>"
                 b"<circle cx='30' cy='17' r='3' stroke-dasharray='5 2.5' stroke-linecap='round'/>"
                 b"<path d='M34 2h4v4h-4zm0 6h4v4h-4z' stroke-dasharray='5 3 4 100'/></g>"), piece=3, rows=3)
    seed("dashes-more-than-an-outline-may-have",
         drawing(b"<path d='M0 12c10-20 30 20 40 0' fill='none' stroke='#000' stroke-dasharray='.001 .002'/>"),
         piece=4, rows=3)
    seed("a-gradient-in-an-svg-that-cuts-off-what-is-in-it",
         drawing(b"<linearGradient id='g' gradientUnits='userSpaceOnUse' x2='30'><stop/><stop offset='1' stop-color='#ccc'/>"
                 b"</linearGradient><svg x='6.5' y='3.25' width='20' height='10'>"
                 b"<rect x='-9' y='-9' width='99' height='99' fill=\"url( '#g' )\"/></svg>"), piece=3, rows=2)
    # Every rotation into the strips' rows, as for a page on a panel that is
    # mounted rotated in its device.
    seed("a-drawing-turned-a-quarter-clockwise", DRAWING, piece=3, rows=2, turn=1)
    seed("things-defined-and-used-turned-a-quarter-anticlockwise", DEFINED, piece=4, rows=3, size=1, turn=2)
    seed("an-svg-that-cuts-off-what-is-in-it-turned-a-half",
         drawing(b"<svg x='4.5' y='3.25' width='20' height='10'><circle cx='10' cy='5' r='11' fill='#444'/></svg>"
                 b"<linearGradient id='g' x2='0' y2='1'><stop/><stop offset='1' stop-color='#ccc'/></linearGradient>"
                 b"<rect x='22' y='2' width='15' height='20' fill='url(#g)'/>"), piece=2, rows=1, turn=3)
    seed("brackets-in-style-deeper-than-are-counted",
         drawing(b"<rect width='9' height='9' style='-x:" + b"(" * 256 + b";fill:#fff" + b")" * 256 + b";fill-opacity:0.5'/>"),
         piece=4)
    seed("comments-and-capitals-in-style",
         drawing(b"<rect width='9' height='9' style='FILL:/* a;b:c */#888;/**/Fill-Opacity/* d */:.5; -x: a/b//c'/>"
                 b"<rect x='10' width='9' height='9' style='fill:#888/'/>"
                 b"<rect x='20' width='9' height='9' style='fill:#888; /* fill:#000'/>"), piece=1, rows=2)
    seed("stops-styled-by-a-sheet",
         drawing(b"<style>.from{stop-color:#000;color:#444} .to{stop-color:currentColor} stop{stop-opacity:.75}</style>"
                 b"<g color='steelblue'><linearGradient id='g'><stop class='from' offset='0'/>"
                 b"<stop offset='1' class='to'/><stop class='to' color='LightGrey' style='stop-opacity:1'/>"
                 b"<stop stop-color='currentColor' color='rgba(0,0,0,.5)'/></linearGradient>"
                 b"<rect x='2' y='2' width='30' height='10' fill='url(#g)' stroke='darkred'/></g>"
                 b"<style>.late{stop-color:#888}</style>"), piece=3, rows=3)
    seed("numbers-with-more-digits-than-are-kept",
         drawing(b"<rect x='99999999999e-10' y='0.2e1' width='1234567890123456789012e-20' height='5e0'/>"
                 b"<path d='M2000000000000000000e-17 12h10e0v1073741825e-8z'/>"), piece=2)
    seed("strings-in-style",
         drawing(b"<rect width='9' height='9' style=\"font-family:'a/*;(';/* b */fill:#888;font:'c\\';d'\"/>"
                 b"<rect x='10' width='9' height='9' style='font-family:\"e\\\\\";fill:url(#g) /* f */ #444'/>"
                 b"<rect x='20' width='9' height='9' style=\"fill:#888;font-family:'never ended;fill:#000\"/>"),
         piece=1, rows=2)
    seed("declarations-that-are-not-valid",
         drawing(b"<style>rect{stroke:#444}.late{color:#fff}</style>"
                 b"<rect width='9' height='9' style='fill:bogus;stroke-width:wide' fill='#888' stroke-width='2'/>"
                 b"<rect x='10' width='9' height='9' fill-opacity='.5' style='fill-opacity:much;opacity:x;color:y'/>"
                 b"<path d='M2 12h36' stroke-dasharray='2 6' style='stroke-dasharray:bogus;stroke-linejoin:sharp'/>"
                 b"<g color='rgba(0,0,0,.5)'><linearGradient id='g'>"
                 b"<stop color='white' style='color:inherit;stop-color:bogus' stop-color='currentColor'/>"
                 b"<stop offset='.5' style='stop-color:inherit;stop-opacity:inherit' stop-color='#fff' stop-opacity='0'/>"
                 b"<stop offset='1' class='late' stop-color='currentColor' color='inherit'/></linearGradient>"
                 b"<style>stop{color:#888}rect{color:#444;stop-color:#000}</style>"
                 b"<rect y='14' width='40' height='8' fill='url(#g)'/></g>"), piece=3, rows=3)
    seed("keywords-of-display-visibility-and-overflow",
         drawing(b"<style>rect{display:none}.v{visibility:hidden}</style>"
                 b"<rect width='9' height='9' style='display:inline flow-root'/>"
                 b"<rect x='10' width='9' height='9' style='display:block flow list-item;fill:revert-layer' fill='#888'/>"
                 b"<rect x='20' width='9' height='9' style='display:flex grid' display='bogus'/>"
                 b"<g visibility='hidden' opacity='.5' color='#444'>"
                 b"<rect class='v' y='10' width='9' height='9' display='revert' style='visibility:bogus;opacity:inherit'/>"
                 b"<rect y='10' x='10' width='9' height='9' display='inline' visibility='revert' color='currentColor'/></g>"
                 b"<svg x='20' y='10' width='4' height='4' overflow='visible hidden'><circle r='9' display='block'/></svg>"
                 b"<g overflow='visible'><svg x='30' y='10' width='4' height='4' overflow='hidden' style='overflow:inherit'>"
                 b"<circle r='9' display='ruby' opacity='revert'/></svg>"
                 b"<svg x='30' width='4' height='4' overflow='auto' style='overflow:revert'><circle r='9'/></svg></g>"),
         piece=2, rows=2)
    seed("reverting-inline-declarations",
         drawing(b"<style>rect{display:inline/**/flex;marker:url(#m)}</style>"
                 b"<linearGradient id='g'><stop stop-color='#888' style='stop-color:black;stop-color:revert-layer'/>"
                 b"</linearGradient><g display='contents' opacity='0' transform='translate(8)'>"
                 b"<rect width='8' height='8' fill='url(#g)' style='fill:black;fill:revert-layer;marker:revert'/>"
                 b"<rect x='10' width='8' height='8' style='display:contents;marker-start:revert'/>"
                 b"<path d='M0 12h30' stroke='black' style='stroke:none;stroke:revert-layer;display:in/**/line'/></g>"),
         piece=1, rows=3)
    seed("declarations-in-a-sheet-that-are-important-or-not-valid",
         drawing(b"<style>.a{fill:#888 !important;fill:#444;stroke:#000;stroke:oklch(1 0 0);marker:none ! /**/ important}"
                 b"rect{fill:#ccc!important;stroke-width:3;fill:!important}.a{marker:url(#m);opacity:.5;opacity:much}"
                 b"stop{stop-color:#222 !important;stop-color:bogus}</style>"
                 b"<rect class='a' width='9' height='9' style='fill:#000;stroke-width:1 !important;stroke-width:5'/>"
                 b"<rect x='12' width='9' height='9' class='a' style='fill:#222 !important;fill:revert-layer !important'/>"
                 b"<linearGradient id='g'><stop style='stop-color:#fff'/></linearGradient>"
                 b"<rect y='12' width='30' height='9' style='fill:url(#g) !important;fill:#fff'/>"), piece=3, rows=3)
    seed("properties-that-are-not-applied",
         drawing(b"<style>rect{x:3;transform:none;vector-effect:none}.b{r:4;paint-order:markers stroke}</style>"
                 b"<rect width='9' height='9' transform='translate(2)' style='width:4;transform:scale(2);transform:revert-layer'/>"
                 b"<circle class='b' cx='20' cy='6' r='5' transform='none' vector-effect='non-scaling-stroke'/>"
                 b"<svg y='12' width='9' height='9' style='x:4;width:2'><g paint-order='stroke'><rect width='4' height='4'/></g></svg>"
                 b"<path d='" + LONG_DATA + b"' transform='none' style='transform:none'/>"), piece=2, rows=2)
    seed("more-classes-than-are-kept",
         drawing(b"<style>.st1{fill:#888}.st12{fill:#444}</style><rect width='9' height='9' class='" + b"x" * 60 + b" st12'/>"
                 b"<rect x='10' width='9' height='9' class='" + b"x" * 60 + b" st1  '/>"
                 b"<rect x='20' width='9' height='9' class='st1 " + b"y" * 90 + b" st12'/>"), piece=1, rows=2)
    seed("a-sheet-and-a-picture-in-defs-larger-than-the-room",
         drawing(b"<defs><style>@font-face{src:url(data:," + b"A" * 300 + b")}.a{fill:#888}</style><image id='i' href='data:,"
                 + b"B" * 300 + b"'/><metadata about='" + b"C" * 99 + b"'>" + b"D" * 99 + b"</metadata>"
                 b"<rect id='r' class='a' width='9' height='9'/></defs><use href='#r'/><use href='#r' x='12'/><use href='#i'/>"),
         piece=3, rows=2, room=4)
    seed("cut-short-before-a-stroke",
         b"<svg width='40' height='24'><path d='M4 4h20v9h-20zM9 9h20v9h-20z' fill='#888' stroke='#000' stroke-width='3'/>",
         piece=2, rows=3)
    # Path data that waits in the memory for definitions until its tag ends:
    # with room for it, and with room for the data of neither path. An entity is
    # where the renderer's own room for data ends.
    held = drawing(b"<style>.a{stroke:#000;stroke-width:2}</style><path d='" + LONG_DATA + b"' fill='#999' class='a'/>"
                   b"<defs><rect id='r' width='4' height='4'/></defs>"
                   b"<path stroke='#444' d='" + b" " * 9 + LONG_DATA[:515] + b"&#32;" * 5 + LONG_DATA[515:]
                   + b"' transform='translate(1 -9)'/><use href='#r' x='30'/>")
    seed("long-path-data-held-until-its-tag-ends", held, piece=5, rows=3)
    seed("long-path-data-held-in-what-definitions-leave-free", held, piece=2, rows=4, room=6)
    seed("long-path-data-with-too-little-room-to-hold-it", held, piece=3, rows=3, room=5)
    seed("gradients-that-inherit-from-later-and-radial-ones",
         drawing(b"<radialGradient id='r' cx='3' x1='9' href='#t' spreadMethod='repeat'/>"
                 b"<linearGradient id='g' x2='.4' href='#s'/><linearGradient id='s' href='#r' gradientUnits='userSpaceOnUse'/>"
                 b"<linearGradient id='t' x1='4' x2='20' gradientTransform='rotate(20)'><stop/>"
                 b"<stop offset='.8' stop-color='#ddd'/></linearGradient><linearGradient id='self' href='#self'/>"
                 b"<style>.a{fill:url(#s)}</style><rect class='a' width='30' height='9'/>"
                 b"<rect y='9' width='30' height='9' fill='url(#g)'/><rect x='30' width='9' height='9' fill='url(#self) #888'/>"
                 b"<rect x='30' y='9' width='9' height='9' fill='url(#r) #444'/>"), piece=3, rows=3)
    seed("things-used-from-hidden-groups",
         drawing(b"<g display='none'><rect id='a' width='4' height='3'/><defs><path id='b' d='M0 0h5v5z'/></defs>"
                 b"<g id='c' display='none'><circle id='d' r='4'/></g></g><use href='#a' x='9'/><use href='#b' y='9'/>"
                 b"<use href='#c'/><use href='#d' x='20' y='9'/>"), piece=2, rows=3)
    seed("hidden-content-larger-than-its-share-of-the-room",
         drawing(b"<svg style='display:none'><rect id='a' width='4' height='3'/>" + b"<g id='g'><path d='M0 0h9'/></g>" * 12
                 + b"<rect id='z' width='4' height='3'/></svg><defs><path id='b' d='M0 0h5v5z'/></defs>"
                 b"<use href='#a' x='9'/><use href='#z' y='9'/><use href='#b' x='20'/>"), piece=3, rows=2, room=5)
    seed("initial-and-unset",
         drawing(b"<style>.a{fill:initial;stroke:unset;opacity:UNSET;overflow:initial}stop{stop-color:unset}</style>"
                 b"<g fill='#888' stroke='#444' stroke-width='3' stroke-dasharray='4 1' visibility='hidden' color='#ccc'>"
                 b"<rect class='a' x='2' y='2' width='9' height='9' opacity='.1' visibility='initial'/>"
                 b"<rect x='14' y='2' width='9' height='9' style='visibility:initial;stroke-width:initial;stroke-dasharray:unset;"
                 b"fill:revert;transform:unset;marker:initial;display:initial'/>"
                 b"<path d='M2 14h30v6' visibility='unset' style='visibility:visible;color:unset;fill:currentColor;"
                 b"stroke-linejoin:initial;stroke-linecap:unset;stroke-miterlimit:initial;stroke-dashoffset:initial'/></g>"),
         piece=1, rows=3)
    seed("radii-in-one-direction",
         drawing(b"<ellipse cx='9' cy='9' rx='5'/><ellipse cx='20' cy='9' ry='5' rx='-1' stroke='#888'/>"
                 b"<ellipse cx='30' cy='9' rx='0' ry='5'/><rect y='14' width='30' height='9' rx='-1' ry='3'/>"), piece=2, rows=2)
    seed("nothing", b"")
