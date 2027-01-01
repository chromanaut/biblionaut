"""The seeds of the fuzz target picture_size (tests/fuzz/picture_size_fuzz.cpp).

Its input: byte 0 (the kind of picture to read the file as, and the bytes per
call), then the picture's file.
"""

from __future__ import annotations

import struct

from .registry import write, made_for


def make() -> None:
    """Makes seeds of each kind of picture whose size the target reads: files
    from the seeds of the png and jpeg targets, GIFs of both versions, and SVGs
    that state their size in every way. The target reads each file as its own
    kind, and some as another kind."""
    kinds = {"other": 0, "jpeg": 1, "png": 2, "gif": 3, "svg": 4}

    def seed(name: str, file: bytes, kind: str, piece: int = 0) -> None:
        write("picture_size", name, bytes([kinds[kind] | (piece << 3)]) + file)

    for target, kind in (("png", "png"), ("jpeg", "jpeg")):
        for name, data in made_for(target)[:6]:
            seed(f"{target}-{name}", data[2:], kind, piece=(5 + len(name)) % 8)
    png = made_for("png")[0][1][2:]
    seed("png-read-as-jpeg", png, "jpeg")
    seed("png-read-as-nothing", png, "other")
    seed("png-cut-in-its-header", png[:20], "png", piece=0)
    for version in (b"GIF87a", b"GIF89a"):
        seed(f"gif-{version[3:5].decode()}a", version + struct.pack("<HH", 300, 2) + b"\x80\x00\x00", "gif", piece=0)
    seed("gif-of-no-width", b"GIF89a" + struct.pack("<HH", 0, 2) + b"\x80\x00\x00", "gif")
    seed("gif-of-another-version", b"GIF88a" + struct.pack("<HH", 4, 2), "gif")
    seed("gif-cut-short", b"GIF89a\x03", "gif")
    drawings = {
        "svg-width-and-height": "<?xml version='1.0'?><svg xmlns='http://www.w3.org/2000/svg' width='600' height='800'>"
                                "<rect width='10' height='10'/></svg>",
        "svg-view-box": "<svg viewBox='0 0 120 90'/>",
        "svg-width-and-box": "<svg width='240' viewBox='0 0 120 90'/>",
        "svg-nothing-said": "<svg/>",
        "svg-percentages": "<svg width='100%' height='50%' viewBox='0 0 7 3'/>",
        "svg-units": "<svg width='3in' height='2cm'/>",
        "svg-fractions": "<svg width='10.4' height='0.2'/>",
        "svg-of-nothing": "<svg width='0' height='5'/>",
        "svg-cut-in-its-tag": "<svg width='5",
        "svg-long-before-its-tag": "<!-- " + "a comment " * 200 + "--><svg width='5' height='6'/>",
    }
    for number, (name, text) in enumerate(drawings.items()):
        seed(name, text.encode(), "svg", piece=number % 8)
    write("picture_size", "nothing", b"")
