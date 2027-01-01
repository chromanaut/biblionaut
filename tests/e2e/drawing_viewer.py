#!/usr/bin/env python3
"""End-to-end test of the drawing viewer in the desktop application.

The application runs with BN_DRAWINGS over a folder that represents the card,
with drawings and pictures that this test generates. The test presses Down to
show each file, and then the first one again.

The viewer shows each file first in black and white and then in grays, and the
simulated X4 saves a PNG of its panel at each refresh. The test compares the
second PNG with the output of `bn-svg draw`, `bn-png read`, `bn-jpeg read`, or
`bn-gif read` for the same file at the size that fits the page. The test itself
centers that output and rotates it into the panel's orientation. The viewer
dithers to the panel's four levels, so the test compares the average darkness of
blocks of pixels, not single pixels.

The test schedules presses by the clock, not by the application's turns. It
repeats the run with more time if the run has not shown every file.

usage: drawing_viewer.py APP BN_SVG BN_PNG BN_JPEG BN_GIF BN_TRACE WORK_DIR
"""

from __future__ import annotations

import shutil
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import gif_tool  # noqa: E402  (found through the path set just above)
import jpeg_tool  # noqa: E402
from support import Failure, expect, log_lines, run, run_application, without_battery  # noqa: E402


# The X4's panel in its own orientation, and the page in the reading
# orientation, which is the panel rotated a quarter turn clockwise.
PANEL_WIDTH, PANEL_HEIGHT = 800, 480
PAGE_WIDTH, PAGE_HEIGHT = PANEL_HEIGHT, PANEL_WIDTH
BLOCK = 16

DRAWINGS = {
    # Wider than the page in proportion, so it fills the width and is centered
    # vertically.
    "a-shapes.svg": "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 60 40'>"
                    "<rect x='2' y='2' width='20' height='12'/><circle cx='45' cy='28' r='9' fill='#666'/>"
                    "<path d='M5 35h20l-10-12z' fill='#aaa'/></svg>",
    # Taller than the page in proportion, so it fills the height and is centered
    # horizontally. It has a gradient and a style sheet.
    "b-gradient.svg": "<svg xmlns='http://www.w3.org/2000/svg' width='30' height='60'>"
                      "<style>.band { fill: url(#g) }</style>"
                      "<linearGradient id='g' x2='0' y2='1'><stop stop-color='#000'/><stop offset='1' stop-color='#fff'/>"
                      "</linearGradient><rect class='band' x='3' y='3' width='24' height='54'/></svg>",
    # Enough shapes that the viewer needs many turns to draw them, and text,
    # which the viewer leaves out and logs.
    "c-many.svg": "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
                  + "".join(f"<rect x='{(n * 7) % 90}' y='{(n * 13) % 90}' width='8' height='8' fill='#{(n * 37) % 200:02x}{(n * 37) % 200:02x}{(n * 37) % 200:02x}'/>"
                            for n in range(300))
                  + "<text x='10' y='50'>Words</text></svg>",
}
# The viewer must skip this file.
OTHERS = {"notes.txt": "Not a drawing."}


def made_picture() -> bytes:
    """Returns a PNG that fills the height of the page: a gradient from black at
    the top to white at the bottom, crossed by a black bar and a white bar."""
    width, height = 90, 200
    rows = []
    for y in range(height):
        row = bytearray(min(255, y * 256 // height) for _ in range(width))
        if 40 <= y < 60:
            row[10:80] = bytes(70)
        if 140 <= y < 160:
            row[10:80] = bytes([255]) * 70
        rows.append(b"\x00" + bytes(row))

    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def made_jpegs() -> dict[str, bytes]:
    """Returns two JPEGs, which jpeg_tool encodes. Both fill the width of the
    page.

    The baseline one is gray, and large enough that the viewer decodes it at a
    half. It has a dark bar and a gray disc on a light background.

    The progressive one is in color, sampled 4:2:0. The viewer decodes it at its
    own size from every scan, some of which refine earlier scans. Its gray is a
    dark band on a light background, with a gradient below.
    """
    width, height = 960, 576
    rows = []
    for y in range(height):
        row = bytearray([230]) * width
        if 96 <= y < 200:
            row[96:864] = bytes([20]) * 768
        for x in range(384, 576):
            if (x - 480) ** 2 + (y - 400) ** 2 < 96 ** 2:
                row[x] = 100
        rows.append(bytes(row))
    steps = {0: jpeg_tool.STANDARD_STEPS[0]}
    baseline = jpeg_tool.Plan(width, height, 0xC0, [(1, 1, 1, 0)], [rows], steps, scans=[([0], 0, 63, 0, 0)])
    width, height = 240, 384
    gray = []
    for y in range(height):
        if 64 <= y < 160:
            gray.append(bytes([30]) * width)
        elif y >= 224:
            gray.append(bytes(min(255, x) for x in range(width)))
        else:
            gray.append(bytes([220]) * width)
    colour = [bytes([128]) * (width // 2) for _ in range(height // 2)]
    progressive = jpeg_tool.Plan(
        width, height, 0xC2, [(1, 2, 2, 0), (2, 1, 1, 1), (3, 1, 1, 1)], [gray, colour, colour],
        {0: jpeg_tool.STANDARD_STEPS[0], 1: jpeg_tool.STANDARD_STEPS[1]},
        scans=[([0, 1, 2], 0, 0, 0, 1), ([0], 1, 5, 0, 1), ([1], 1, 63, 0, 0), ([2], 1, 63, 0, 0),
               ([0], 6, 63, 0, 1), ([0], 1, 63, 1, 0), ([0, 1, 2], 0, 0, 1, 0)])
    rng = jpeg_tool.random.Random(1)
    return {"e-photograph.jpg": jpeg_tool.encode(baseline, rng, extras=False),
            "f-progressive.jpeg": jpeg_tool.encode(progressive, rng, extras=False)}


def made_gif() -> bytes:
    """Returns a GIF, which gif_tool encodes. The viewer enlarges it three times
    to fill the width of the page.

    Its image is smaller than its screen and centered on it. The first color of
    the table is black but marked transparent, so it must show as white, as the
    screen around the image does. The image has a dark disc and gray bars.
    """
    width, height = 128, 96
    indices = bytearray()
    for y in range(height):
        for x in range(width):
            if (x - 40) ** 2 + (y - 48) ** 2 < 30 ** 2:
                indices.append(3)
            elif 80 <= x < 120 and (y // 8) % 2 == 0:
                indices.append(1 + (y // 8) % 15)
            else:
                indices.append(0)
    rng = jpeg_tool.random.Random(2)
    table = b"".join(bytes([level * 17] * 3) for level in range(16))
    screen = b"GIF89a" + struct.pack("<HHBBB", 160, 120, 0xF3, 0, 0) + table
    control = b"\x21\xf9\x04\x01\x00\x00\x00\x00"
    image = b"\x2c" + struct.pack("<HHHHB", 16, 12, width, height, 0) + b"\x04" + \
        gif_tool.blocks(gif_tool.lzw(bytes(indices), 4, rng), rng)
    return screen + control + image + b"\x3b"


PICTURES = {"d-picture.png": made_picture(), **made_jpegs(), "g-rings.gif": made_gif()}


def read_png(path: Path) -> tuple[int, list[list[float]]]:
    """Returns the bits per pixel of a PNG of the panel, and its rows of
    lightness, from 0 for black to 1 for white. The simulated panel writes one
    bit per pixel while it shows only black and white, and two once it shows
    grays. It applies no filter to the rows."""
    data = path.read_bytes()
    expect(data[:8] == b"\x89PNG\r\n\x1a\n", f"{path} is not a PNG file")
    at, idat, width, height = 8, b"", 0, 0
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        if kind == b"IHDR":
            width, height, depth = struct.unpack(">IIB", body[:9])
            expect(depth in (1, 2), f"{path} has neither one nor two bits per pixel")
        elif kind == b"IDAT":
            idat += body
        at += 12 + length
    raw = zlib.decompress(idat)
    row_bytes = (width * depth + 7) // 8
    top = (1 << depth) - 1
    rows = []
    for y in range(height):
        line = raw[y * (row_bytes + 1):(y + 1) * (row_bytes + 1)]
        expect(line[0] == 0, f"{path}: a row has a filter other than none")
        rows.append([((line[1 + x * depth // 8] >> (8 - depth - x * depth % 8)) & top) / top for x in range(width)])
    return depth, rows


def read_pgm(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    fields, at = [], 0
    while len(fields) < 4:
        while data[at:at + 1].isspace():
            at += 1
        end = at
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[at:end])
        at = end
    width, height = int(fields[1]), int(fields[2])
    return width, height, data[at + 1:at + 1 + width * height]


def expected_panel(bn_svg: str, work: Path, name: str) -> list[list[float]]:
    """Returns how dark each pixel of the panel should be, from 0 to 1, for a
    drawing that bn-svg draws at the size that fits the page."""
    file = work / "card" / "drawings" / name
    size = run(bn_svg, "draw", file, "--width", "1")
    words = size.stderr.split(b"a drawing of ")[1].split(b",")[0].split(b" by ")
    across, down = float(words[0]), float(words[1])
    fit = ["--width", str(PAGE_WIDTH)] if across * PAGE_HEIGHT >= down * PAGE_WIDTH else ["--height", str(PAGE_HEIGHT)]
    picture = work / f"{name}.pgm"
    done = run(bn_svg, "draw", file, *fit, "--out", picture)
    expect(done.returncode == 0, f"bn-svg could not draw {name}: {done.stderr!r}")
    width, height, grays = read_pgm(picture)
    left, top = (PAGE_WIDTH - width) / 2, (PAGE_HEIGHT - height) / 2
    dark = [[0.0] * PANEL_WIDTH for _ in range(PANEL_HEIGHT)]
    for y in range(height):
        for x in range(width):
            page_x, page_y = int(round(left + x)), int(round(top + y))
            # Rotates back by a quarter turn: the top of the page is at the left
            # of the panel.
            panel_x, panel_y = page_y, PANEL_HEIGHT - 1 - page_x
            if 0 <= panel_x < PANEL_WIDTH and 0 <= panel_y < PANEL_HEIGHT:
                dark[panel_y][panel_x] = (255 - grays[y * width + x]) / 255
    return dark


def expected_picture(reader: str, work: Path, name: str) -> list[list[float]]:
    """Returns the same as expected_panel() for a picture, which `reader`
    (bn-png, bn-jpeg, or bn-gif) decodes and scales."""
    file = work / "card" / "drawings" / name
    header = run(reader, "header", file).stdout.split()
    across, down = int(header[1]), int(header[2])
    fit = ["--width", str(PAGE_WIDTH)] if across * PAGE_HEIGHT >= down * PAGE_WIDTH else ["--height", str(PAGE_HEIGHT)]
    picture = work / f"{name}.pgm"
    done = run(reader, "read", file, *fit, "--out", picture)
    expect(done.returncode == 0, f"{Path(reader).name} could not read {name}: {done.stderr!r}")
    width, height, grays = read_pgm(picture)
    left, top = (PAGE_WIDTH - width) // 2, (PAGE_HEIGHT - height) // 2
    dark = [[0.0] * PANEL_WIDTH for _ in range(PANEL_HEIGHT)]
    for y in range(height):
        for x in range(width):
            panel_x, panel_y = top + y, PANEL_HEIGHT - 1 - (left + x)
            dark[panel_y][panel_x] = (255 - grays[y * width + x]) / 255
    return dark


def compare(shown: list[list[float]], dark: list[list[float]], what: str) -> float:
    """Compares the darkness of the panel with the expected darkness, block by
    block. Returns the largest difference."""
    worst, total, blocks = 0.0, 0.0, 0
    for top in range(0, PANEL_HEIGHT, BLOCK):
        for left in range(0, PANEL_WIDTH, BLOCK):
            black = sum(1 - shown[y][x] for y in range(top, top + BLOCK) for x in range(left, left + BLOCK))
            wanted = sum(dark[y][x] for y in range(top, top + BLOCK) for x in range(left, left + BLOCK))
            apart = abs(black - wanted) / (BLOCK * BLOCK)
            worst = max(worst, apart)
            total += apart
            blocks += 1
    mean = total / blocks
    # A block at an edge can differ by a few pixels, depending on where the edge
    # and the dither dots fall. The average difference over the panel must be
    # very small.
    expect(worst <= 0.2 and mean <= 0.01, f"{what}: blocks of the panel are up to {worst:.3f} darker or lighter than "
                                           f"they should be, {mean:.4f} on average")
    return worst


def viewer_lines(bn_trace: str, capture: Path, kind: str = "what") -> list[str]:
    """Returns the viewer's log lines of one kind: the result for each file
    ("what"), the time it took ("timed"), or what the cache did ("cache")."""
    def kind_of(line: str) -> str:
        return "timed" if " timed: " in line else "cache" if " cache: " in line else "what"

    return [line for line in without_battery(log_lines(bn_trace, capture)) if kind_of(line) == kind]


def main() -> int:
    if len(sys.argv) != 8:
        print(__doc__, file=sys.stderr)
        return 2
    app, bn_svg, bn_png, bn_jpeg, bn_gif, bn_trace = sys.argv[1:7]
    work = Path(sys.argv[7])
    shutil.rmtree(work, ignore_errors=True)
    folder = work / "card" / "drawings"
    folder.mkdir(parents=True)
    for name, text in {**DRAWINGS, **OTHERS}.items():
        (folder / name).write_text(text)
    for name, data in PICTURES.items():
        (folder / name).write_bytes(data)
    names = sorted([*DRAWINGS, *PICTURES])
    # Every file, and then the first again. Each takes two refreshes: one in
    # black and white, and the gray pass.
    shown = names + names[:1]
    refreshes = 2 * len(shown)
    try:
        for seconds in (4, 8, 16):
            for old in work.glob("panel-*.png"):
                old.unlink()
            # Removes the pictures that the previous attempt cached.
            (work / "card" / ".biblionaut" / "drawing-pictures").unlink(missing_ok=True)
            presses = ",".join(f"{seconds * 1000 * step}:down" for step in range(1, len(shown)))
            done = run_application(app, seconds * 1000 * len(shown), BN_STORAGE=work / "card", BN_DRAWINGS=1,
                                   BN_DISPLAY_OUT=work / "panel", BN_SERIAL_OUT=work / "serial.bin", BN_INPUT=presses)
            expect(done.returncode == 0, f"the desktop application exited with {done.returncode}: {done.stderr!r}")
            lines = viewer_lines(bn_trace, work / "serial.bin")
            if len(list(work.glob("panel-*.png"))) >= refreshes and len(lines) >= len(shown):
                break
        pictures = sorted(work.glob("panel-*.png"))
        expect(len(pictures) == refreshes, f"the panel refreshed {len(pictures)} times, expected {refreshes}: {lines}")
        # The viewer reads the first file from the cache when it shows the file
        # again.
        for number, (line, name) in enumerate(zip(lines, shown)):
            kind = "picture" if name in PICTURES else "drawing"
            came = "from the cache" if number == len(names) else "ok"
            expect(line.startswith(f"{kind} {names.index(name) + 1} of {len(names)}: {name}, {came}, "),
                   f"line {number + 1}: {line!r}")
        cached = viewer_lines(bn_trace, work / "serial.bin", "cache")
        expect(len(cached) == len(shown) and all(" cache: stored, " in line for line in cached[:-1]) and
               " cache: read " in cached[-1], f"what the cache did: {cached}")
        expect("left out, or not drawn as written: text," in lines[2],
               f"the viewer does not log that it left out the text: {lines[2]!r}")
        expect(", 90x200 gray shown 360x800: reading " in lines[3], f"the picture's line: {lines[3]!r}")
        expect(", 960x576 gray read at 1/2 shown 480x288: reading " in lines[4], f"the baseline JPEG's line: {lines[4]!r}")
        expect(", 240x384 progressive 4:2:0 shown 480x768: reading " in lines[5],
               f"the progressive JPEG's line: {lines[5]!r}")
        expect(", 160x120 89a shown 480x360: reading " in lines[6], f"the GIF's line: {lines[6]!r}")
        # The viewer logs the gray pass of a picture on the line with its times,
        # and that of a drawing on a separate line.
        timed = viewer_lines(bn_trace, work / "serial.bin", "timed")
        grays = [line for line in timed if " gray planes " in line]
        expect(len(grays) == len(shown) and not any("not in grays" in line for line in timed),
               f"the gray passes: {timed}")
        worst = 0.0
        panel = iter(pictures)
        for name in shown:
            first, second = next(panel), next(panel)
            expect(read_png(first)[0] == 1, f"{first.name} ({name}) is not black and white")
            depth, levels = read_png(second)
            expect(depth == 2, f"{second.name} ({name}) shows no grays")
            if name in PICTURES:
                reader = bn_png if name.endswith(".png") else bn_gif if name.endswith(".gif") else bn_jpeg
                dark = expected_picture(reader, work, name)
            else:
                dark = expected_panel(bn_svg, work, name)
            worst = max(worst, compare(levels, dark, f"{second.name} ({name})"))
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"3 drawings and 4 pictures shown in turn and back around to the first, read again from the cache; each "
          f"as bn-svg draws it or bn-png, bn-jpeg or bn-gif reads it, rotated onto the panel, in four levels, with "
          f"every block of {BLOCK} by {BLOCK} pixels within {worst:.3f} of the expected darkness")
    return 0


if __name__ == "__main__":
    sys.exit(main())
