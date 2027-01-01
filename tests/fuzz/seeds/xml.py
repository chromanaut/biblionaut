"""The seeds of the fuzz target xml (tests/fuzz/xml_fuzz.cpp).

Its input: byte 0 (the memory, how many bytes the source returns, and what the
handler does), then a document.
"""

from __future__ import annotations

from .registry import write
from .texts import XHTML


def make() -> None:

    def seed(name: str, memory: int, source: int, behaviour: int, document: bytes) -> None:
        write("xml", name, bytes([memory | (source << 2) | (behaviour << 5)]) + document)

    seed("a-chapter", 0, 0, 0, XHTML)
    seed("a-chapter-a-byte-at-a-time", 0, 1, 0, XHTML)
    seed("stopped-at-the-third-thing", 0, 0, 3, XHTML)
    seed("stopped-at-an-element-with-nothing-in-it", 0, 0, 2, b"<a><b/><c/></a>")
    seed("used-from-inside", 1, 4, 6, XHTML)
    seed("stopped-between-steps", 0, 5, 7, XHTML * 3)
    seed("too-little-memory", 2, 0, 0, b"<a>" + b"<b c='d'>" * 300 + b"</b>" * 300 + b"</a>")
    seed("no-memory-to-begin", 3, 0, 0, XHTML)
    seed("two-bytes-a-character", 0, 3, 0, "﻿<?xml version='1.0' encoding='UTF-16'?><a b='c'>dé中\U0001f600</a>".encode("utf-16-le"))
    seed("one-byte-a-character", 0, 2, 0, b"<?xml version='1.0' encoding='ISO-8859-1'?><a b='\xe9'>caf\xe9 \xfc</a>")
    seed(
        "declarations-of-its-own",
        1,
        0,
        0,
        b'<!DOCTYPE a [<!ENTITY me "a long piece of text"><!ATTLIST a kind CDATA "plain">'
        b"<!ELEMENT a (#PCDATA|b)*>]><a>it is &me;.<b kind='other'/>&nbsp;</a>",
    )
    seed("many-attributes", 0, 6, 0, b"<a " + b" ".join(b'n%d="value %d"' % (i, i) for i in range(40)) + b">text</a>")
    # Documents that fill a batch. The document's length selects how the third
    # parse reads it. With these remainders, it has no limit on tags and pauses
    # after each, in a batch of 4,096 bytes and in the smallest batch.
    for name, remainder in (("a-batch", 6), ("the-smallest-batch", 7)):
        latin = (b"<?xml version='1.0' encoding='ISO-8859-1'?><a>"
                 + (b"<b/>" * 70 + b"<b c='" + b"\xe9" * 700 + b"'/>") * 5 + b"</a>")
        declared = (b"<!DOCTYPE a [<!ATTLIST b c CDATA '" + b"long " * 900 + b"'>]><a>" + b"<b/><b>x</b>" * 12
                    + b"</a>")
        seed(f"short-tags-before-a-long-one-in-{name}", 0, 0, 0, latin + b" " * ((remainder - len(latin)) % 12))
        seed(f"a-long-value-declared-for-short-tags-in-{name}", 0, 0, 0,
             declared + b" " * ((remainder - len(declared)) % 12))
    seed("not-xml", 0, 0, 0, b"<a><b>one</c></a>")
    seed("nothing", 0, 0, 0, b"")
    # Tokens that the parser shortens when it has 16 KB of memory, and that the
    # limiter alone shortens further.
    long_text = ("a long description, café — &amp; more; " * 60).encode()
    seed("a-long-comment", 1, 0, 0, b"<a><!-- " + long_text.replace(b"--", b"- -") * 2 + b" --><b>after</b></a>")
    seed("a-long-instruction", 1, 4, 0, b"<?xml version='1.0'?><a><?note " + long_text + b" ?><b>after</b></a>")
    seed("long-values", 1, 6, 0,
         b'<a><img alt="' + long_text + b"\" title='" + long_text + b"' src=\"picture.jpg\"/><b>after</b></a>")
    seed("more-attributes-than-a-tag-has-room-for", 1, 0, 0,
         b"<a><img " + b" ".join(b'n%d="value %d &lt; &#x2014;"' % (i, i) for i in range(120)) + b" /><b>after</b></a>")
    # Characters of two, three, and four bytes, and references, at every place
    # where a limit falls.
    seed("a-comment-of-long-characters", 1, 0, 0, "<a><!--".encode() + "—é😀".encode() * 120 + b"--><b>after</b></a>")
    seed("an-instruction-of-long-characters", 1, 2, 0,
         b"<a><?note " + "😀—".encode() * 150 + b"?><b>after</b></a>")
    seed("values-of-references-and-long-characters", 1, 4, 0,
         b'<a><img alt="' + b"&amp;&#x2014;" * 90 + b"\" title='" + "é—&lt;😀".encode() * 90
         + b"' src=\"picture.jpg\"/><b>after</b></a>")
    seed("long-tokens-in-a-subset", 1, 3, 0,
         b"<!DOCTYPE a [<!-- it's \" a ]> subset " + b"s" * 400 + b" --><!ENTITY me \"]><!-- '\"><?note " + b"n" * 400
         + b"?>]><a b=\"it's\"><!-- " + b"c" * 400 + b" -->&me;</a>")
