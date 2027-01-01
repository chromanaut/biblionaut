"""Build the optional SD card font for horizontal CJK text (requires fontTools and skia-pathops)."""

import argparse
import hashlib
import io
import pathlib
import struct

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import OverlapMode, instantiateVariableFont

# Noto Sans CJK JP, Sans2.004. See docs/fonts.md for the download and license.
SHA256 = "240c9b83bf7b386edbae39995ae7e068ed4583f484d92e4a74c34158b5f27b1a"
BLOCK = 512
LIMIT = 0x40000


def build(source, output):
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("Expected the pinned Noto Sans CJK JP variable TrueType font")
    font = TTFont(io.BytesIO(data), recalcTimestamp=False)
    # Horizontal text needs only the default glyphs. Delete these tables before
    # instancing, so that the many small fonts do not keep alternate glyphs and
    # large lookup tables.
    for tag in ("BASE", "GDEF", "GPOS", "GSUB", "vhea", "vmtx"):
        if tag in font:
            del font[tag]
    # Remove overlaps here. FreeType would draw an overlapping outline at four
    # times the resolution in each direction, which needs more memory than the
    # font worker has.
    instantiateVariableFont(font, {"wght": 400}, inplace=True, overlap=OverlapMode.REMOVE)
    characters = set(font.getBestCmap())
    if max(characters) >= LIMIT:
        raise ValueError("Character outside the directory")
    static = io.BytesIO()
    font.save(static)
    options = subset.Options()
    options.hinting = False
    options.recalc_timestamp = False
    options.name_IDs = [0, 1, 2, 4, 5, 6, 13, 14]
    # The offset of each block, and of the end of the last one. An empty block
    # has the same offset as the next block. One read of the card can fetch both
    # offsets of a block.
    offsets = []
    with output.open("wb") as out:
        out.write(b"CJK1")
        out.seek(4 + 4 * (LIMIT // BLOCK + 1))
        for first in range(0, LIMIT, BLOCK):
            offsets.append(out.tell())
            keep = characters.intersection(range(first, first + BLOCK))
            if not keep:
                continue
            static.seek(0)
            part = TTFont(static, recalcTimestamp=False)
            pick = subset.Subsetter(options=options)
            pick.populate(unicodes=keep)
            pick.subset(part)
            if set(part.getBestCmap()) != keep:
                raise ValueError(f"Lost characters in range starting at {first:#x}")
            buffer = io.BytesIO()
            part.save(buffer)
            out.write(buffer.getvalue())
        offsets.append(out.tell())
        out.seek(4)
        out.write(struct.pack(f"<{len(offsets)}I", *offsets))
    print(f"{len(characters)} characters in {offsets[-1]} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    build(args.source, args.output)
