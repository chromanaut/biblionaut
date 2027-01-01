"""The seeds of the fuzz target package (tests/fuzz/package_fuzz.cpp).

Its input: byte 0, then (for a book that the target builds) container.xml and the package file.
"""

from __future__ import annotations

import struct

from .builders import Zip
from .registry import write
from .texts import CONTAINER


PACKAGE_3 = b"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:identifier id="id">urn:uuid:00000000-0000-4000-8000-000000000000</dc:identifier>
<dc:title>A  Made
 Book</dc:title><dc:creator>Nobody at All</dc:creator><dc:language>en</dc:language>
<meta property="dcterms:modified">2026-01-01T00:00:00Z</meta>
</metadata>
<manifest>
<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
<item id="cover" href="cover.jpg" media-type="image/jpeg" properties="cover-image"/>
<item id="c1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
<item id="c2" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
<item id="c3" href="ch%203.xhtml" media-type="application/xhtml+xml"/>
<item id="n" href="notes.xhtml" media-type="application/xhtml+xml"/>
<item id="css" href="style.css" media-type="text/css"/>
<item id="up" href="../ch4.xhtml" media-type="application/xhtml+xml"/>
<item id="gone" href="gone.xhtml" media-type="application/xhtml+xml"/>
<item id="c2-again" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
</manifest>
<spine toc="ncx">
<itemref idref="c1"/><itemref idref="c2-again"/><itemref idref="c2"/><itemref idref="c3"/><itemref idref="up"/>
<itemref idref="n" linear="no"/><itemref idref="gone"/><itemref idref="nothing"/><itemref idref="c1"/>
</spine>
</package>
"""


PACKAGE_2 = b"""<?xml version="1.0"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:opf="http://www.idpf.org/2007/opf">
<dc:title>An Older Made Book</dc:title><dc:creator opf:role="aut">Nobody</dc:creator><dc:language>en-GB</dc:language>
<meta name="cover" content="cover"/>
</metadata>
<manifest>
<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
<item id="cover" href="cover.jpg" media-type="image/jpeg"/>
<item id="c1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
<item id="c2" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
</manifest>
<spine toc="ncx"><itemref idref="c1"/><itemref idref="c2"/></spine>
<guide><reference type="cover" title="Cover" href="ch1.xhtml"/></guide>
</package>
"""


def make() -> None:

    def made(name: str, choices: int, container: bytes, package: bytes) -> None:
        write("package", name, bytes([choices]) + struct.pack("<H", len(container)) + container + package)

    usual = CONTAINER % b"OEBPS/content.opf"
    made("epub-3", 0x00, usual, PACKAGE_3)
    made("epub-2", 0x00, usual, PACKAGE_2)
    made("compressed-and-last-first", 0x30, usual, PACKAGE_3)
    made("zip-with-a-comment", 0x50, usual, PACKAGE_2)
    made("little-room-for-the-package", 0x04, usual, PACKAGE_3)
    made("no-room-for-the-package", 0x06, usual, PACKAGE_2)
    made("little-room-for-the-parser", 0x08, usual, PACKAGE_3)
    made("package-named-with-percent", 0x00, CONTAINER % b"OEBPS/content%2Eopf", PACKAGE_2)
    made("package-that-is-not-there", 0x00, CONTAINER % b"OEBPS/other.opf", PACKAGE_2)
    made("container-that-names-nothing", 0x00, b"<container><rootfiles/></container>", PACKAGE_2)
    made("package-cut-short", 0x10, usual, PACKAGE_3[: PACKAGE_3.index(b"</spine>") + 8])
    made("package-with-no-spine", 0x00, usual, PACKAGE_3[: PACKAGE_3.index(b"<spine")] + b"</package>")
    # One file under a hundred ids, the first of which is the nav, and a spine
    # that lists each id twice: two hundred documents with one entry in the ZIP
    # file.
    ids = [b"id%d" % i for i in range(100)]
    items = b"".join(
        b'<item id="%s" href="ch1.xhtml" media-type="application/xhtml+xml"%s/>\n'
        % (name, b' properties="nav"' if i == 0 else b"")
        for i, name in enumerate(ids)
    )
    refs = b"".join(b'<itemref idref="%s"/>' % name for name in ids)
    manifest = PACKAGE_3[PACKAGE_3.index(b"<manifest>") : PACKAGE_3.index(b"</spine>") + 8]
    made(
        "one-file-under-a-hundred-ids",
        0x00,
        usual,
        PACKAGE_3.replace(manifest, b"<manifest>\n" + items + b"</manifest>\n<spine>\n" + refs + refs + b"\n</spine>"),
    )

    # A book from a system where file names ignore case: the container names the
    # package, and the package names its files, in other cases than the ZIP file
    # does.
    made(
        "paths-in-other-cases",
        0x00,
        CONTAINER % b"oebps/Content.OPF",
        PACKAGE_3.replace(b'href="nav.xhtml"', b'href="NAV.xhtml"')
        .replace(b'href="cover.jpg"', b'href="Cover.JPG"')
        .replace(b'href="ch1.xhtml"', b'href="Ch1.XHTML"')
        .replace(b'href="text/ch2.xhtml"', b'href="Text/CH2.xhtml"'),
    )

    # A cover that only its name identifies, and one that the metadata
    # identifies by its path, both after pictures that are not the cover. Then
    # metadata that comes after the manifest.
    others = (b'<item id="back-cover" href="style.css" media-type="image/png"/>\n'
              b'<item id="discover" href="notes.xhtml" media-type="image/gif"/>\n')
    by_name = PACKAGE_2.replace(b'<meta name="cover" content="cover"/>\n', b"").replace(b"<manifest>\n", b"<manifest>\n" + others)
    made("cover-by-name", 0x00, usual, by_name)
    by_path = PACKAGE_2.replace(b'content="cover"', b'content="./cover%2Ejpg"').replace(b'id="cover"', b'id="c0"')
    made("cover-by-path", 0x00, usual, by_path.replace(b"<manifest>\n", b"<manifest>\n" + others))
    metadata = PACKAGE_2[PACKAGE_2.index(b"<metadata") : PACKAGE_2.index(b"<manifest>")]
    made("cover-named-after-the-manifest", 0x00, usual,
         PACKAGE_2.replace(metadata, b"").replace(b"<spine", metadata + b"<spine"))

    # The same kind of book as a whole ZIP file.
    book = Zip()
    book.add("mimetype", b"application/epub+zip")
    book.add("META-INF/container.xml", usual, deflated=True)
    book.add("OEBPS/content.opf", PACKAGE_2, deflated=True)
    book.add("OEBPS/toc.ncx", b"<ncx/>")
    book.add("OEBPS/cover.jpg", b"not a picture")
    book.add("OEBPS/ch1.xhtml", b"<html/>", deflated=True)
    book.add("OEBPS/text/ch2.xhtml", b"<html/>")
    write("package", "a-whole-zip-file", bytes([0x01]) + book.finish())
