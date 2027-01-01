"""The seeds of the fuzz target css (tests/fuzz/css_fuzz.cpp).

Its input: byte 0 (how the source returns bytes), then a style sheet.
"""

from __future__ import annotations

from .registry import write


SHEET = b"""@charset "utf-8";
@import url("more.css");
/* The body, and what is in it. */
body { margin: 0 5%; font: 1em/1.4 Georgia, "Times New Roman", serif; text-align: justify }
h1, h2, h3.sub { font-weight: bold; text-align: center; page-break-before: always; margin: 2em 0 1em }
p { text-indent: 1.5em; margin: 0; widows: 2 }
p.first, h1 + p, blockquote > p:first-child { text-indent: 0 }
p.first::first-letter { float: left; font-size: 3em; line-height: 1; padding: 0 0.1em 0 0 }
div#cover img, .full { width: 100%; height: auto }
a:link, a:visited { text-decoration: none; color: #036 }
.sc { font-variant: small-caps } sup { vertical-align: super; font-size: 75% }
table td[colspan], li::before { display: none }
html { font-variant-numeric: oldstyle-nums } td { font-variant-numeric: tabular-nums lining-nums }
"""


MEDIA_SHEET = b"""@media not amzn-mobi { .k { margin-left: 12pt } }
@media amzn-kf8 { .k { margin-left: 0 } }
@media screen and (max-width: 420px) { body { margin: 0 } }
@media all { @media print { p { display: none } } i { font-style: normal !important } }
@font-face { font-family: "A Face"; src: url(data:font/ttf;base64,AAAA;BBBB) }
@page { margin: 1em; @bottom-center { content: counter(page) } }
@import 'late.css' screen;
.after { float: right; margin: 1px 2px 3px 4px; break-inside: avoid-page }
"""


MISTAKES_SHEET = (b"\xef\xbb\xbf<!--\n} p { margin-top: 1em margin-bottom: 2em; text-indent: 0 }\n"
                  b"p { b { margin: 0 } float: left } i { width: calc(1em; float: left }\n"
                  b"@import url(a.css; q { } u { font-family: \"open;\n margin: 1 em; margin-top: 1em }\n"
                  b"s, , t,, { padding: 1px -1px; height: 5vh; width: 99999999999999px; line-height: 1e3 }\n"
                  b".\\31 0, .a\\:b, DIV.Up#Id, .\\0, .x\\0z, #a#b, p..q { line-height: 1.2.3; line-height: 120% }\n"
                  b"-->\n.end { font: bold 2em; font: caption; font: italic 700 x-large/normal a , \"B  c\" ")


# Every form of attribute condition, and an element directly after another. Then
# brackets that hold no valid condition.
ATTRIBUTES_SHEET = rb"""@namespace epub "http://www.idpf.org/2007/ops";
h2 + p, h1+p.first, div > h2 + p i { text-indent: 0 }
section[epub|type~="chapter"] > p, [hidden], a[href^='#'], td[colspan="2"] p, li[class] + li { margin: 0 }
[lang|=en], [title$="say \"hi\""], [data-x*=q i], [ *|type = "a" S ], [|title], [a|b|=c] { margin: 0 }
[EPUB|Type~="Note"], [\65 pub|t\79pe], [a="1\
2"], [a='\41 b\0 c'], [a=\31 0], [a="]{,;"], a.x[href]#y[rel=""]:link { margin: 0 }
[], [a=], [a=1], [=b], [a b], [a=b ii], [a==b], [a~b], [a|], [a|b|c], [*|], [a='b'x], h|p { margin: 0 }
p[a][b][c][d][e][f][g][h][i], p[a] q[b] r[c] s[d] t[e] u[f] v[g] w[h], + p, p + + q, a ~ b { margin: 0 }
[a , b { margin: 0 }
[a="b
], b { margin: 0 }
.caf\e9, .\1F600 z, .-x, [a='\e9\1F600 '] { margin: 0 }
*, * > p, div *[x], 1a, p$, li:nth-child(2n+1) + li, p:not(.a, [b="c)"]) + q { margin: 0 }
p:, q::, li:lang("\)") { margin: 0 }
.end[x] { float: left }
"""


# Attribute values that are cut short: by the end of the brackets' text after a
# backslash, and by the end of the line. Some have text after them.
CUT_SHORT_SHEET = (b'[a=b i i], [a="b\\ \n{ margin: 0 }\n[a="b\n{ margin: 0 }\n[a=b, c { margin: 0 }\n'
                   b'[a="b\\\n c"], [a=\'b { margin: 0 }\n.end { float: left }\n')


# Every kind of font family: named by a keyword, by a known name in any
# spelling, by a short known name that counts only as a whole word, and by
# nothing known. Also names that contain a known name but must not match it.
FAMILIES_SHEET = rb"""body { font-family: "AGaramondPro-Italic-0855", Georgia, serif }
h1 { font-family: 'Trade Gothic LT Std', Arial-R, sans-serif; font: italic bold 1.5em/1.2 "Helvetica Neue", Arial }
pre, code { font-family: "Letter Gothic", Ubuntu Mono, "Courier New", monospace }
.hand { font-family: Monotype Corsiva, "Bradley Hand", cursive }
.icon { font-family: "Material Icons", FontAwesome, fantasy }
.odd { font-family: Monotype Sorts, Handel, "Shift Light", "No Such Face" }
.free { font-family: "Hand of Handel", Georgia } .freer { font-family: Mono Monotype Monotype, serif }
.words { font-family: Aerial, Sometimes, Latona, Times_New_Roman, TIMES, lato-light }
.far { font-family: \65 b garamond, "caf\e9  sans", ui-monospace, system-ui, math, "", ,, }
.end { font-family: inherit; font: 12px x }
"""


# The marker of a list item, set by its own property and by the shorthand that
# sets three properties. Also values that the CSS reader ignores.
LISTS_SHEET = rb"""ol.toc, nav ol { list-style-type: none } ul { list-style-type: square }
ol.a { list-style-type: lower-alpha } ol.b { list-style-type: UPPER-LATIN } ol.i { list-style-type: lower-roman }
ol.z { list-style-type: decimal-leading-zero; list-style-type: lower-greek }
ul.plain { list-style: none } ul.in { list-style: circle inside url("dot.png") } ul.pic { list-style: url(d.png) }
ul.two { list-style: disc square } ul.odd { list-style: none disc; list-style: outside none upper-roman }
li { list-style: inherit !important; list-style-position: inside; list-style-image: none; list-style: url(x }
.end { list-style: initial; list-style: ; list-style-type: disc inside }
"""


# The borders along the top and the bottom of a box, set by every property and
# shorthand that sets them. Also values that the CSS reader ignores.
BORDERS_SHEET = rb"""hr { border: none; border-top: 1px solid #000; width: 25%; margin: 1.5em auto }
hr.space { border: 0; height: 2em } hr.thin { border-style: inset none; border-width: thin 0 thick }
p.box { border: thick double RGB(0, 0, 0); border-bottom: medium dashed currentColor }
h2 { border-bottom-style: Groove; border-bottom-width: 0.1em; border-top-width: 2pt; border-top-style: hidden }
.odd { border: solid solid; border: 1px 2px; border: red blue; border: #12 solid; border: solid 10% }
.more { border-style: solid none dotted ridge outset; border-width: 1px inherit; border-top: inherit }
.end { border: initial !important; border-left: 1px solid; border-color: red; border: ; border-top-width: -1px }
"""


def make() -> None:

    def seed(name: str, source: int, sheet: bytes) -> None:
        write("css", name, bytes([source]) + sheet)

    seed("a-sheet", 0, SHEET)
    seed("a-sheet-a-byte-at-a-time", 1, SHEET)
    seed("media-and-other-at-rules", 3, MEDIA_SHEET)
    seed("mistakes", 5, MISTAKES_SHEET)
    seed("what-is-asked-of-attributes", 0, ATTRIBUTES_SHEET)
    seed("what-is-asked-of-attributes-a-few-bytes-at-a-time", 3, ATTRIBUTES_SHEET)
    seed("values-of-attributes-cut-short", 2, CUT_SHORT_SHEET)
    seed("a-style-attribute", 0, b"margin-left: 2em; font-weight: 700 !important; color: red; font-family: \"a;b\", serif")
    seed("a-style-attribute-with-comments", 0,
         b"/* a; b */ margin-left/**/: 2em; font-family: \"a/*b\", 'c*/d'; text-indent: \\/* 0 */ 1em; float: /*/ */ left /* c")
    seed("a-style-attribute-with-a-comment-in-a-long-declaration", 0,
         b"font-family: " + b"a" * 300 + b"/* b */" + b"c" * 300 + b"; float: left")
    seed("the-first-in-its-parent", 0,
         b"p:first-child, :FIRST-CHILD, div > p.x:first-child[y]#z + :first-child, a:link:first-child { margin: 0 }\n"
         b"p::first-child, p:first-child(1), p:last-child, p:first-childs, p:not(:first-child), q { float: left }\n"
         b"p:first-child:first-child::first-letter, p::before:first-child { width: 1px }\n")
    seed("a-media-query", 0, b"only screen and (max-width: 420px), not amzn-mobi")
    seed("what-stands-before-an-item-of-a-list", 0, LISTS_SHEET)
    seed("what-stands-before-an-item-of-a-list-two-bytes-at-a-time", 2, LISTS_SHEET)
    seed("the-lines-along-a-top-and-a-bottom", 0, BORDERS_SHEET)
    seed("the-lines-along-a-top-and-a-bottom-two-bytes-at-a-time", 2, BORDERS_SHEET)
    seed("the-kinds-of-face", 0, FAMILIES_SHEET)
    seed("the-kinds-of-face-a-few-bytes-at-a-time", 3, FAMILIES_SHEET)
    seed("what-comes-before-and-after", 0,
         b"q::before { content: open-quote } q:after { content: close-quote } .n::before { content: no-open-quote }\n"
         b".n::after { content: no-close-quote } .e::before, .e::after { content: \"\" } .s::before { content: '' }\n"
         b".x::before { content: none } .y::after { content: normal } .z::before { content: inherit }\n"
         b".kept { quotes: none } .back { quotes: auto } .list { quotes: \"<\" \">\" }\n"
         b".text::before { content: \"(\" } .two::after { content: open-quote \"x\" } .what::after { content: attr(x) }\n"
         b"p::before::after { content: none } p::after .x { content: none } .misplaced { content: open-quote }\n")
    seed("how-white-space-is-laid-out", 0,
         b"pre { white-space: pre } .w { white-space: Pre-Wrap } .l { white-space: pre-line } .n { white-space: nowrap }\n"
         b".b { white-space: break-spaces } .i { white-space: inherit } .x { white-space: initial; white-space: normal }\n"
         b".moz { white-space: -moz-pre-wrap } .two { white-space: collapse wrap } .none { white-space: }\n")
    seed("how-an-element-is-placed", 0,
         b"sub, sup { vertical-align: baseline; position: relative } sup { top: -0.5em } sub { bottom: -0.25em }\n"
         b".s { position: Static } .a { position: absolute; top: 10% } .f { position: fixed } .k { position: sticky }\n"
         b".i { position: inherit; top: inherit; bottom: initial } .w { position: -webkit-sticky }\n"
         b".t { top: 1px 2px } .b { bottom: auto; top: none } .l { left: 0 }\n")
    seed("how-letters-are-cased", 0,
         b".u { text-transform: Uppercase } .l { text-transform: lowercase } .c { text-transform: capitalize }\n"
         b".n { text-transform: none } .i { text-transform: inherit } .x { text-transform: initial }\n"
         b".w { text-transform: full-width } .two { text-transform: uppercase full-width } .e { text-transform: }\n")
    seed("how-far-apart-letters-are", 0,
         b"h1 { letter-spacing: 0.12em } .p { letter-spacing: -1PX } .r { letter-spacing: .1rem } .z { letter-spacing: 0 }\n"
         b".n { letter-spacing: Normal } .i { letter-spacing: inherit } .x { letter-spacing: initial }\n"
         b".c { letter-spacing: 10% } .u { letter-spacing: 2 } .a { letter-spacing: auto } .e { letter-spacing: }\n"
         b".two { letter-spacing: 1px 2px } .far { letter-spacing: 99999999999em }\n")
    seed("what-is-hidden", 0,
         b".h { visibility: hidden } .c { visibility: Collapse } .v { visibility: visible } .i { visibility: inherit }\n"
         b".x { visibility: initial; opacity: initial } .none { visibility: none } hr { border: hidden }\n"
         b".z { opacity: 0 } .f { opacity: .0% } .b { opacity: -1.5 } .e { opacity: 0.0E+12 } .o { opacity: 0.001 }\n"
         b".n { opacity: inherit } .p { opacity: 1. } .u { opacity: 0px } .w { opacity: 1e } .t { opacity: 0 0 }\n")
    seed("a-list-of-families", 0, b'"AGaramondPro-Italic-0855", Monotype Sorts, "Shift Light", Arial-R, sans-serif')
    seed("a-family-with-a-long-name", 0,
         b"x " * 70 + b"garamond, " + b"q" * 70 + b"courier, " + b"1 2 3 " * 30 + b"script")
    seed("longer-than-there-is-room-for", 6,
         b", ".join(b"p.class-number-%d" % n for n in range(80)) + b" { margin: 0 }\nq { font-family: " + b"x" * 600 +
         b"; float: left }\n" + b" > ".join(b"a" for _ in range(9)) + b" {}\np" + b".c" * 13 + b" {}\n")
    seed("nothing", 0, b"")
