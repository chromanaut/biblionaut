"""The seeds of the fuzz target svg_tags (tests/fuzz/svg_tags_fuzz.cpp).

Its input: byte 0 (how the file is split and returned), then a file.
"""

from __future__ import annotations

from .registry import write
from .texts import DRAWING, LONG_DATA


def make() -> None:

    def seed(name: str, piece: int, taken: int, file: bytes) -> None:
        write("svg_tags", name, bytes([piece | (taken << 3)]) + file)

    seed("a-drawing", 0, 0, DRAWING)
    seed("a-drawing-a-byte-at-a-time", 1, 0, DRAWING)
    seed("a-drawing-with-its-values-handed-back", 5, 1, DRAWING)
    seed("a-long-value-handed-back-three-bytes-at-a-time", 6, 2, b"<path d='" + LONG_DATA + b"' fill='#000'/>")
    seed("entities-and-characters-by-number", 3, 0,
         b"<a b='&lt;&gt;&amp;&quot;&apos;&#65;&#x20AC;&#x1F600;&ns_svg;&#0;&#xD800;'>x &amp; y &; R&D &amp z</a>")
    seed("comments-instructions-and-a-document-type", 2, 0,
         b"<?xml version='1.0'?><!DOCTYPE svg PUBLIC '-//W3C//DTD SVG 1.1//EN' \"svg11.dtd\" [\n"
         b"  <!ENTITY ns_svg \"http://www.w3.org/2000/svg\">\n  <!ENTITY more '>>'>\n]>\n"
         b"<!-- a comment -- with > and <tags/> in it ---><?php echo '?'; ?><svg/>")
    seed("comments-and-instructions-inside-a-document-type", 2, 0,
         b"<!DOCTYPE svg [\n<!-- it's > a ] comment -- - -->\n<?b isn't ]> ? > ?>\n<!ENTITY e \"f\">\n"
         b"<!ENTITY g '<!--'> <!-h ']>' >\n]><svg/>")
    seed("text-marked-as-text", 4, 3, b"<style><![CDATA[ .a > .b { fill: red } ]] ]]]></style><a><![CDATA[x]y]]z]]]]></a>")
    seed("a-name-too-long", 0, 0, b"<" + b"n" * 60 + b" " + b"a" * 60 + b"='1'></" + b"n" * 60 + b">")
    seed("either-quote-and-space-anywhere", 4, 0, b"<a\n  b = \"it's\"\tc\r\n=\n'say \"x > y\"' d e=''  >\n</a  >")
    seed("not-closed", 0, 0, b"<svg><g><rect/>")
    seed("closed-twice", 0, 0, b"<svg></svg></svg>")
    seed("cut-short-inside-a-value", 7, 0, DRAWING[: DRAWING.index(b"rotate(15") + 6])
    seed("not-tags", 0, 0, b"<a>< b/><1/></><!-x-->")
    seed("nothing", 0, 0, b"")
