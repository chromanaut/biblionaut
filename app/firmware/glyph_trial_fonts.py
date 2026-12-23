"""Prepare the X4 glyph trial's fonts partition from the standard image and Noto Serif Regular."""

import argparse
from hashlib import sha256
from pathlib import Path
import struct

MIB = 1024 * 1024
FONT_SHA256 = "a15cfbbc1539d707115111d672d590a3d70d4f74b4c0a315956da20ae19a14e1"


def pack(image: bytes, font: bytes) -> bytes:
    if (len(image) < 16 or image[:4] != b"BNFN" or struct.unpack_from("<I", image, 8)[0] != len(image)
            or len(image) > 12 * MIB):
        raise ValueError("expected a complete fonts image of at most 12 MiB")
    if sha256(font).hexdigest() != FONT_SHA256:
        raise ValueError("the trial requires the pinned NotoSerif-Regular.ttf")
    return image.ljust(12 * MIB, b"\xff") + (b"BNGT" + font).ljust(2 * MIB, b"\xff")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("font", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    try:
        data = pack(args.image.read_bytes(), args.font.read_bytes())
        with args.out.open("xb") as output:
            output.write(data)
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
