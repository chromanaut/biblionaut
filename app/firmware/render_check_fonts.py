#!/usr/bin/env python3
"""Packs font files into what the render check expects in the fonts partition.

    render_check_fonts.py PARTITION_BYTES OUT FONT...

The firmware's render check (main/render_check.h) reads the fonts it draws
from the start of the fonts partition:

    bytes 0 to 7     "BNRENDER"
    bytes 8 to 11    the format, 1
    bytes 12 to 15   how many fonts follow, at most 8
    then for each    its offset, its length, and its name in 24 bytes, ended
                     by a zero byte

The numbers are little-endian. Each font starts on a multiple of 64 KB, the
size of the pages in which a device maps flash. A font's name is its file's
name, cut to 23 characters, which is also the name `bn-font render-check`
reports it under.

The check writes to the last megabyte of the partition, so the fonts must end
before it.
"""

import os
import struct
import sys

PAGE = 65536
SCRATCH = 1048576
MOST_FONTS = 8


def main(arguments):
    if len(arguments) < 3:
        sys.stderr.write(__doc__)
        return 2
    partition = int(arguments[0], 0)
    out = arguments[1]
    fonts = arguments[2:]
    if len(fonts) > MOST_FONTS:
        sys.stderr.write(f"render_check_fonts.py: at most {MOST_FONTS} fonts, not {len(fonts)}\n")
        return 1
    image = bytearray(b"\xff" * PAGE)
    header = bytearray(b"BNRENDER" + struct.pack("<II", 1, len(fonts)))
    for path in fonts:
        with open(path, "rb") as file:
            data = file.read()
        name = os.path.basename(path).encode("utf-8")[:23]
        header += struct.pack("<II24s", len(image), len(data), name)
        image += data
        image += b"\xff" * (-len(image) % PAGE)
    image[: len(header)] = header
    if len(image) > partition - SCRATCH:
        sys.stderr.write(
            f"render_check_fonts.py: the fonts occupy {len(image)} bytes, and the partition has room for "
            f"{partition - SCRATCH} before the megabyte the check writes to\n"
        )
        return 1
    with open(out, "wb") as file:
        file.write(image)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
