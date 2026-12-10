#!/usr/bin/env python3
"""End-to-end check of the drawing viewer in the desktop application, run by CTest.

The desktop application runs with BN_DRAWINGS over a folder that stands in
for the card, whose drawings folder holds a few drawings and pictures
generated here, and the test presses Down to go from each one to the next
and back around to the first. The simulated X4 saves a picture of its panel
at each refresh, and the test compares each with what the drawing should
look like there, computed here: `bn-svg draw` draws the file at the size it
should have on the page in its reading orientation, and the test rotates
that picture a quarter turn, as the X4's panel is rotated, and centers it
on the page. The test compares the pictures in the same way with what
`bn-png read`, `bn-jpeg read` or `bn-gif read` produces from each at the
size it should be shown at: a PNG file; a baseline JPEG large enough to be
decoded at a half; a progressive JPEG, decoded from its first scan at an
eighth and enlarged; and a GIF whose image does not fill its screen, with a
color that marks transparent pixels. The simulated X4 shows four levels:
the viewer dithers each drawing and picture, all of which have grays, to
the four levels, and shows it first in black and white and then with a gray
pass, which saves a second picture of the panel. So the test compares the
two in blocks of pixels: how dark each block is overall. The test reads the
viewer's log lines back with bn-trace.

The test times the presses by the clock, not by the application's turns,
and runs the application again with more time if a run has not shown every
drawing in time.

usage: drawing_viewer.py APP BN_SVG BN_PNG BN_JPEG BN_GIF BN_TRACE WORK_DIR
"""

from __future__ import annotations

import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves a compiled copy of jpeg_tool beside it.

import gif_tool  # noqa: E402  (found through the path set just above)
import jpeg_tool  # noqa: E402


class Failure(Exception):
    pass


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


# The X4's panel, in its own orientation, and the page in its reading
# orientation: the panel rotated a quarter turn clockwise.
PANEL_WIDTH, PANEL_HEIGHT = 800, 480
PAGE_WIDTH, PAGE_HEIGHT = PANEL_HEIGHT, PANEL_WIDTH
BLOCK = 16

DRAWINGS = {
    # Wider than the page for its height: as wide as it, centered vertically.
    "a-shapes.svg": "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 60 40'>"
                    "<rect x='2' y='2' width='20' height='12'/><circle cx='45' cy='28' r='9' fill='#666'/>"
                    "<path d='M5 35h20l-10-12z' fill='#aaa'/></svg>",
    # Taller than the page for its width: as high as the page, centered
    # horizontally. A gradient, and a style sheet.
    "b-gradient.svg": "<svg xmlns='http://www.w3.org/2000/svg' width='30' height='60'>"
                      "<style>.band { fill: url(#g) }</style>"
                      "<linearGradient id='g' x2='0' y2='1'><stop stop-color='#000'/><stop offset='1' stop-color='#fff'/>"
                      "</linearGradient><rect class='band' x='3' y='3' width='24' height='54'/></svg>",
    # Many shapes, so that drawing it takes many turns; and text, which the
    # viewer leaves out and reports leaving out.
    "c-many.svg": "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
                  + "".join(f"<rect x='{(n * 7) % 90}' y='{(n * 13) % 90}' width='8' height='8' fill='#{(n * 37) % 200:02x}{(n * 37) % 200:02x}{(n * 37) % 200:02x}'/>"
                            for n in range(300))
                  + "<text x='10' y='50'>Words</text></svg>",
}
# A file that the viewer must skip.
OTHERS = {"notes.txt": "Not a drawing."}


def made_picture() -> bytes:
    """A PNG picture, taller than the page for its width, so that it is as high as the page and centered
    horizontally: a gradient from black at the top to white at the bottom, crossed by a black and a white bar."""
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
    """Two JPEG pictures, made by jpeg_tool's encoder. A baseline gray one of 960 by 576, wider than the page for
    its height, so that it is as wide as the page and decoded at a half: a dark bar and a gray disc on a light
    background. And a progressive one in color, sampled 4:2:0, of 240 by 384, also as wide as the page and decoded
    at an eighth: its gray is a dark band across a light background, with a gradient below it."""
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
        scans=[([0, 1, 2], 0, 0, 0, 1), ([0], 1, 5, 0, 0), ([1], 1, 63, 0, 0), ([2], 1, 63, 0, 0),
               ([0], 6, 63, 0, 0), ([0, 1, 2], 0, 0, 1, 0)])
    rng = jpeg_tool.random.Random(1)
    return {"e-photograph.jpg": jpeg_tool.encode(baseline, rng, extras=False),
            "f-progressive.jpeg": jpeg_tool.encode(progressive, rng, extras=False)}


def made_gif() -> bytes:
    """A GIF picture, made by gif_tool's encoder, of 160 by 120, wider than the page for its height, so that it is
    as wide as the page and enlarged three times. Its image is 128 by 96, centered on its screen, which is white
    around it. The image uses a color table of sixteen grays, the first of them black and marked transparent, which
    also shows as white: a dark disc and bars of grays on a transparent background."""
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


def run(command: list, **more) -> subprocess.CompletedProcess:
    return subprocess.run([str(part) for part in command], capture_output=True, check=False, **more)


def read_png(path: Path) -> tuple[int, list[list[float]]]:
    """A panel picture's bits per pixel, and its rows, with each pixel's lightness: 1 for white, 0 for black, and
    the grays between. The simulated panel writes one bit per pixel while it shows only black and white and two once
    it shows grays, uncompressed, with a filter byte of none before each row."""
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
    """How dark each pixel of the panel should be, from 0 to 1: the drawing at its size on the page, centered on it,
    rotated into the panel's rows."""
    file = work / "card" / "drawings" / name
    size = run([bn_svg, "draw", file, "--width", "1"])
    words = size.stderr.split(b"a drawing of ")[1].split(b",")[0].split(b" by ")
    across, down = float(words[0]), float(words[1])
    fit = ["--width", str(PAGE_WIDTH)] if across * PAGE_HEIGHT >= down * PAGE_WIDTH else ["--height", str(PAGE_HEIGHT)]
    picture = work / f"{name}.pgm"
    done = run([bn_svg, "draw", file, *fit, "--out", picture])
    expect(done.returncode == 0, f"bn-svg could not draw {name}: {done.stderr!r}")
    width, height, grays = read_pgm(picture)
    left, top = (PAGE_WIDTH - width) / 2, (PAGE_HEIGHT - height) / 2
    dark = [[0.0] * PANEL_WIDTH for _ in range(PANEL_HEIGHT)]
    for y in range(height):
        for x in range(width):
            page_x, page_y = int(round(left + x)), int(round(top + y))
            # Rotated back a quarter turn: the page's top is the panel's left.
            panel_x, panel_y = page_y, PANEL_HEIGHT - 1 - page_x
            if 0 <= panel_x < PANEL_WIDTH and 0 <= panel_y < PANEL_HEIGHT:
                dark[panel_y][panel_x] = (255 - grays[y * width + x]) / 255
    return dark


def expected_picture(reader: str, work: Path, name: str) -> list[list[float]]:
    """The same for a picture: as `bn-png`, `bn-jpeg` or `bn-gif` decodes it and scales it to the size it is shown
    at, as large as fits on the page and centered on it, rotated into the panel's rows."""
    file = work / "card" / "drawings" / name
    header = run([reader, "header", file]).stdout.split()
    across, down = int(header[1]), int(header[2])
    fit = ["--width", str(PAGE_WIDTH)] if across * PAGE_HEIGHT >= down * PAGE_WIDTH else ["--height", str(PAGE_HEIGHT)]
    picture = work / f"{name}.pgm"
    done = run([reader, "read", file, *fit, "--out", picture])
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
    """Compares the panel with how dark it should be, a block at a time. Returns the largest difference."""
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
    # A block that an edge crosses can be off by a few pixels' worth,
    # depending on where the drawing's edge falls and where the dither dots
    # fall beside it; over the whole picture, the difference is very small.
    expect(worst <= 0.2 and mean <= 0.01, f"{what}: blocks of the panel are up to {worst:.3f} darker or lighter than "
                                           f"they should be, {mean:.4f} on average")
    return worst


def log_lines(bn_trace: str, capture: Path, kind: str = "what") -> list[str]:
    """The log lines that the viewer sent: those that report the result for each drawing ("what"), those that report
    where its time went ("timed"), or those that report what the cache did ("cache")."""
    done = run([bn_trace, capture])
    lines = [line.split(" log  ", 1)[1] for line in done.stdout.decode("utf-8", "replace").splitlines() if " log  " in line]

    def kind_of(line: str) -> str:
        return "timed" if " timed: " in line else "cache" if " cache: " in line else "what"

    return [line for line in lines if kind_of(line) == kind]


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
    # Each in turn, and back around to the first. Each takes two refreshes:
    # one in black and white, and the gray pass.
    shown = names + names[:1]
    refreshes = 2 * len(shown)
    try:
        # Down after each drawing has had its time, and on to the first again.
        for seconds in (4, 8, 16):
            for old in work.glob("panel-*.png"):
                old.unlink()
            # Nothing kept from the previous attempt.
            shutil.rmtree(work / "card" / ".biblionaut" / "picture-cache", ignore_errors=True)
            presses = ",".join(f"{seconds * 1000 * step}:down" for step in range(1, len(shown)))
            environment = {**os.environ, "BN_STORAGE": str(work / "card"), "BN_DRAWINGS": "1",
                           "BN_DISPLAY_OUT": str(work / "panel"), "BN_SERIAL_OUT": str(work / "serial.bin"),
                           "BN_INPUT": presses}
            done = run([app, "--run-ms", str(seconds * 1000 * len(shown))], env=environment)
            expect(done.returncode == 0, f"the desktop application exited with {done.returncode}: {done.stderr!r}")
            lines = log_lines(bn_trace, work / "serial.bin")
            if len(list(work.glob("panel-*.png"))) >= refreshes and len(lines) >= len(shown):
                break
        pictures = sorted(work.glob("panel-*.png"))
        expect(len(pictures) == refreshes, f"the panel refreshed {len(pictures)} times, expected {refreshes}: {lines}")
        # Each line names the drawing or picture and its result; the first,
        # shown again after going around, comes from the cache.
        for number, (line, name) in enumerate(zip(lines, shown)):
            kind = "picture" if name in PICTURES else "drawing"
            came = "from the cache" if number == len(names) else "ok"
            expect(line.startswith(f"{kind} {names.index(name) + 1} of {len(names)}: {name}, {came}, "),
                   f"line {number + 1}: {line!r}")
        cached = log_lines(bn_trace, work / "serial.bin", "cache")
        expect(len(cached) == len(shown) and all(" cache: stored, " in line for line in cached[:-1]) and
               " cache: read " in cached[-1], f"what the cache did: {cached}")
        expect("left out, or not drawn as written: text," in lines[2],
               f"the viewer does not log that it left out the text: {lines[2]!r}")
        expect(", 90x200 gray shown 360x800: reading " in lines[3], f"the picture's line: {lines[3]!r}")
        expect(", 960x576 gray read at 1/2 shown 480x288: reading " in lines[4], f"the baseline JPEG's line: {lines[4]!r}")
        expect(", 240x384 progressive 4:2:0 read at 1/8 shown 480x768: reading " in lines[5],
               f"the progressive JPEG's line: {lines[5]!r}")
        expect(", 160x120 89a shown 480x360: reading " in lines[6], f"the GIF's line: {lines[6]!r}")
        # Each reports its gray pass: a picture on its timed line, a
        # drawing on a separate line.
        timed = log_lines(bn_trace, work / "serial.bin", "timed")
        grays = [line for line in timed if " gray planes " in line]
        expect(len(grays) == len(shown) and not any("not in grays" in line for line in timed),
               f"the gray passes: {timed}")
        worst = 0.0
        panel = iter(pictures)
        for name in shown:
            # First in black and white, then in grays.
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
