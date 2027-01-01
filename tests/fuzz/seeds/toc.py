"""The seeds of the fuzz target toc (tests/fuzz/toc_fuzz.cpp).

Its input: byte 0 (which tables the book has, which one the target requests, and
when the handler stops the reader), byte 1 (the parser's memory, and whether the
package lists many more files), then the nav, the NCX, or both.
"""

from __future__ import annotations

import struct

from .registry import write
from .texts import XHTML, NAV


NCX = b"""<?xml version="1.0" encoding="UTF-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
<head><meta name="dtb:depth" content="3"/></head>
<docTitle><text>A Made Book</text></docTitle>
<navMap>
<navPoint id="p1" playOrder="1"><navLabel><text>One</text></navLabel><content src="ch1.xhtml"/></navPoint>
<navPoint id="p2" playOrder="2"><navLabel><text>Part the
 Second</text></navLabel><content src="text/ch2.xhtml"/>
<navPoint id="p3" playOrder="3"><navLabel><text>Two</text></navLabel><content src="text/ch2.xhtml#start"/></navPoint>
<navPoint id="p4" playOrder="4"><navLabel><text>Three</text></navLabel><content src="ch%203.xhtml#a-place"/>
<navPoint id="p5" playOrder="5"><navLabel><text>Deeper</text></navLabel><content src="ch%203.xhtml#deeper"/></navPoint>
</navPoint></navPoint>
<navPoint id="p6" playOrder="6"><navLabel><text>Notes</text></navLabel><content src="notes.xhtml"/></navPoint>
</navMap>
<pageList><pageTarget id="pg1" type="normal" value="1"><navLabel><text>1</text></navLabel><content src="ch1.xhtml#p1"/></pageTarget></pageList>
</ncx>
"""


def make() -> None:

    def seed(name: str, tables: int, kind: int, stop: int, *files: bytes, deflated: bool = False, parser: int = 0) -> None:
        choices = tables | (kind << 2) | (0x10 if deflated else 0) | (stop << 5)
        body = files[0] if len(files) == 1 else struct.pack("<H", len(files[0])) + files[0] + files[1]
        write("toc", name, bytes([choices, parser]) + body)

    seed("nav", 0, 0, 0, NAV)
    seed("ncx", 1, 0, 0, NCX)
    seed("both-and-the-best-is-asked-for", 2, 0, 0, NAV, NCX, deflated=True)
    seed("both-and-the-ncx-is-asked-for", 2, 2, 0, NAV, NCX)
    seed("a-nav-and-the-ncx-is-asked-for", 0, 2, 0, NAV)
    seed("nav-stopped-after-two", 0, 1, 2, NAV, deflated=True)
    seed("ncx-stopped-after-one", 1, 2, 1, NCX)
    seed("nav-cut-short", 0, 0, 0, NAV[: NAV.index(b"Notes")])
    seed("ncx-with-little-room-for-the-parser", 1, 0, 0, NCX, parser=1)
    long_label = ("A label that goes on, and on, with café and 中文 in it; " * 8).encode()
    seed("nav-with-a-long-label", 0, 0, 0, NAV.replace(b"One", long_label, 1))
    seed("not-a-table-of-contents", 0, 0, 0, XHTML)
    # The target requests the best of the two. The nav has no entries, so the
    # reader reads the NCX instead.
    seed("both-and-the-nav-is-no-table-of-contents", 2, 0, 0, XHTML, NCX)
    seed("both-and-the-nav-stops-being-xml-at-once", 2, 0, 0, b"<html><body><nav>&nbsp; never closed", NCX,
         deflated=True)
    # Tables with many links, in a book whose package lists a thousand more
    # files, so that a step looks up only a few of the links.
    links = b"".join(b'<li><a href="%s"/></li>' % name for name in (b"notes.xhtml", b"ch1.xhtml", b"gone.xhtml")) * 40
    seed("dense-nav-of-a-book-of-many-files", 0, 0, 0,
         b'<html xmlns:epub="http://www.idpf.org/2007/ops"><nav epub:type="toc"><ol>' + links + b"</ol></nav></html>",
         parser=14)
    points = b'<navPoint><content src="ch1.xhtml"/></navPoint><navPoint><content src="notes.xhtml"/></navPoint>' * 40
    seed("dense-ncx-of-a-book-of-many-files", 1, 0, 0, b"<ncx><navMap>" + points + b"</navMap></ncx>", parser=14)
