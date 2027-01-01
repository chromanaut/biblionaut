"""The seeds of the fuzz target xml_repair (tests/fuzz/xml_repair_fuzz.cpp).

Its input: byte 0 (the bytes passed at a time, and the room that the repairer
has to write into), then a document.
"""

from __future__ import annotations

from .registry import write
from .texts import XHTML


def make() -> None:

    def seed(name: str, document: bytes, *, piece: int = 0, room: int = 0) -> None:
        write("xml_repair", name, bytes([piece | (room << 3)]) + document)

    # Documents that are XML, which the repairer does not change.
    seed("a-chapter", XHTML)
    seed("a-chapter-a-byte-at-a-time", XHTML, piece=1, room=1)
    seed("empty-elements-written-whole", b"<html><body><p>a<br/>b<img src='x'/><hr></hr></p></body></html>", room=2)
    seed("one-byte-a-character", b"<?xml version='1.0' encoding='ISO-8859-1'?><a b='\xe9'>caf\xe9 \x93q\x94</a>")
    seed("declarations-of-its-own", b'<!DOCTYPE a [<!ENTITY me "x"><!-- ] > --><!ATTLIST a k CDATA "]">]><a>&me;</a>')
    seed("long-empty-end-tag", b"<p>before<br></br" + b" " * 100 + b">after</p>", piece=1, room=1)
    seed("long-declaration", b"<?xml version='1.0'" + b" " * 100 + b"encoding='ISO-8859-1'?><p>caf\xe9</p>", piece=1)
    seed("long-references", b"<!DOCTYPE p SYSTEM 'x.dtd'><p>&#" + b"0" * 40 + b"65;&" + b"n" * 100 + b";</p>", room=1)
    seed("brackets-and-references", b"<p>]]&amp;> ]&#93;]></p>", piece=1, room=1)
    # Mistakes that the repairer repairs.
    seed("slash-after-value", b"<p>A<span hidden=x/>B<img src=images/cover.png/></p>", piece=1, room=1)
    seed("a-tag-closed-out-of-turn", b"<html><body><p><b>x<i>y</b>z</i></p><P>q</p></body></html>", piece=3)
    seed("empty-elements-without-their-slash",
         b"<html><head><link rel=stylesheet href=a.css><meta charset=utf-8></head>"
         b"<body><p>a<br>b<img src='x.png'>c<br>\n </br>d</p></body></html>", piece=2, room=3)
    seed("html-names-and-no-dtd", b"<!DOCTYPE html><html><p a='caf&eacute;'>a&nbsp;b&mdash;c&foo;d</p></html>")
    seed("ampersands-and-less-thans", b"<p a='x<y&z=1'>AT&T &amp; 3<4 ]]> &#0;&#X41;&#;</p>", room=4)
    seed("attributes-without-quotes", b"<td align=center nowrap class='a'b='c' d=x\"y / e>x</td>")
    seed("dashes-in-a-comment", b"<p><!-- a -- b --->x<!---->y</p>")
    seed("after-the-root", b"<html><body/></html>\n<!-- c --><?pi?>trailing<p>x</p></html>")
    seed("not-utf-8", b"<p a='\x01x'>\x80\xc3(\xc0\xaf\xed\xa0\x80\xf4\x90\x80\x80\xef\xbf\xbf\x0c</p>", piece=5)
    seed("left-open-at-the-end", b"<html><body><p>a<b>b<!-- c", piece=6)
    seed("left-open-in-a-tag", b"<html><body><p a='x")
    seed("deeper-than-it-keeps", b"<html>" + b"<d>" * 70 + b"x</i>" + b"</d>" * 3)
    seed("names-longer-than-it-keeps", b"<html><" + b"n" * 70 + b">x</i><" + b"m" * 120 + b"></x>")
    seed("two-bytes-a-character", "\ufeff<p>a&b</x>".encode("utf-16-le"))
    seed("nothing", b"")
