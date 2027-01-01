"""Checks a version 7 font partition image against the checksums that the firmware
expects.

    check_fonts.py IMAGE CHECKSUMS

IMAGE is builtin/fonts.bin or builtin/fonts-update.bin, which omits the glyph
store. CHECKSUMS lists the CRC-32 of each font file, one per line in hex.
"""

from pathlib import Path
from struct import unpack_from
import sys
from zlib import crc32

PAGE = 65536
STORE = 13 * 1024 * 1024
MAGIC = b"BNF\x07"
HEADER = 20 + 112 * 4 + 30 * (16 + 112 * 8)  # BuiltinFace index and size rows


def check(image: bytes, pins: list[int]) -> None:
    if len(image) not in (STORE, STORE + 1024 * 1024):
        sys.exit("This reader needs a complete fonts image or its cache-preserving update.")
    directory = image[80 * PAGE:80 * PAGE + 60]
    if (len(pins) != 13 or directory[:4] != MAGIC
            or crc32(directory[:-4]) != unpack_from("<I", directory, 56)[0]):
        sys.exit("Invalid v7 font directory or checksum list. Rebuild fonts.")

    end = 81
    for i, expected in enumerate(pins):
        first, pages = unpack_from("<HH", directory, 4 + 4 * i)
        if first != end or not 1 <= pages <= 12 or (first + pages) * PAGE > STORE:
            sys.exit(f"Invalid page range for font {i}.")
        end += pages
        slot = image[first * PAGE:end * PAGE]
        magic, index, size, plan_size, metrics = unpack_from("<4sIIII", slot)
        if (magic != MAGIC or index != i or not size or plan_size < 24
                or HEADER + size + plan_size > len(slot)):
            sys.exit(f"Invalid header for font {i}.")
        plan = slot[-plan_size:]
        if (crc32(slot[HEADER:HEADER + size]) != expected
                or unpack_from("<4sI", plan) != (b"BNP\x02", expected)):
            sys.exit(f"Font {i} does not match the reader. Check BN_FONTS_IMAGE and BN_FONT_CHECKSUMS.")
        if (crc32(slot[20:HEADER], expected) != metrics
                or crc32(plan[:-4]) != unpack_from("<I", plan, plan_size - 4)[0]):
            sys.exit(f"Corrupt measurements or plan for font {i}.")


if __name__ == "__main__":
    check(Path(sys.argv[1]).read_bytes(), [int(line, 16) for line in Path(sys.argv[2]).read_text().splitlines()])
