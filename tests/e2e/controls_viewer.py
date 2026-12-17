#!/usr/bin/env python3
"""End-to-end check of the controls viewer in the desktop application, run by CTest.

`bn-font` makes a fonts image of Courier Prime, which the build downloads. The
test runs the desktop application with BN_CONTROLS naming that image, first as
an X4, whose buttons step the sliders, and then as a T5, whose touch panel
sets them with a finger. It checks what the viewer logs:

  - Right raises the marked slider by its step, Left lowers it, and Up, Down
    and Confirm each mark the other slider; a slider stays within 0 and its
    most however often a button presses past them;
  - on the T5, a finger that lands on a slider's row and slides past the end
    of its track sets the slider to its most, and one that slides past its
    start sets it to 0, wherever across the row it landed; a tap sets a
    slider where it lands, and a touch on Back in the title bar leaves the
    page, which has nothing to go back to;
  - after each run, the last page shown shows the values the buttons and the
    finger left; and while a finger holds a slider, the viewer shows no
    page, so a drag or a tap shows one page, when the finger lifts.

The viewer logs where the sliders' rows run down the page after its first
page, so the test runs it once on the T5 to read them and aims the finger
from them. It times the presses by the clock, not by the application's turns,
and runs the application again with more time if a run has not shown
everything in time.

usage: controls_viewer.py APP BN_FONT BN_TRACE FONT_DIR WORK_DIR
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path


class Failure(Exception):
    pass


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


def run(command: list, **more) -> subprocess.CompletedProcess:
    return subprocess.run([str(part) for part in command], capture_output=True, check=False, **more)


def log_lines(bn_trace: str, capture: Path) -> list[str]:
    done = run([bn_trace, capture])
    return [line.split(" log  ", 1)[1] for line in done.stdout.decode("utf-8", "replace").splitlines()
            if " log  controls: " in line]


ROWS = re.compile(r"^controls: on a page (\d+) by (\d+) px, the sliders' rows run down from (\d+) to (\d+), "
                  r"(\d+) to (\d+)$")
SHOWN = re.compile(r"^controls: page shown, Light (\d+), Warmth (\d+): ")


def run_viewer(app: str, bn_trace: str, image: Path, work: Path, name: str, device: str, presses: str,
               wanted: int) -> list[str]:
    """Runs the viewer with `presses`, longer each time, until it has logged `wanted` lines of what it set."""
    lines: list[str] = []
    for seconds in (4, 8, 16):
        environment = {**os.environ, "BN_CONTROLS": str(image), "BN_DEVICE": device, "BN_DISPLAY_SPEED": "10",
                       "BN_SERIAL_OUT": str(work / f"{name}.bin"), "BN_INPUT": presses}
        for variable in ("BN_TEXT", "BN_BOOK", "BN_DISPLAY_OUT"):
            environment.pop(variable, None)
        done = run([app, "--run-ms", str(seconds * 1000)], env=environment)
        expect(done.returncode == 0, f"the {name} run exited with {done.returncode}: {done.stderr!r}")
        lines = log_lines(bn_trace, work / f"{name}.bin")
        if len([line for line in lines if " set to " in line or "back, to nothing" in line]) >= wanted:
            return lines
    raise Failure(f"the {name} run logged too little in time:\n" + "\n".join(lines))


def last_shown(lines: list[str]) -> tuple[int, int]:
    shown = [SHOWN.match(line) for line in lines]
    shown = [match for match in shown if match]
    expect(bool(shown), "the viewer showed no page:\n" + "\n".join(lines))
    return int(shown[-1].group(1)), int(shown[-1].group(2))


def main() -> int:
    if len(sys.argv) != 6:
        print(__doc__, file=sys.stderr)
        return 2
    app, bn_font, bn_trace = sys.argv[1:4]
    fonts, work = (Path(argument).resolve() for argument in sys.argv[4:6])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        preset = work / "courier.preset"
        preset.write_text(f"sizes 30\nserif regular {fonts / 'CourierPrime-Regular.ttf'}\ncharacters U+0020-U+007E\n")
        image = work / "courier.bnfn"
        done = run([bn_font, "build", preset, "--out", image])
        expect(done.returncode == 0, f"bn-font build exited with {done.returncode}: {done.stderr!r}")

        # The buttons, on an X4. Light starts at 50, in steps of 5 to 100, and
        # Warmth at 5, in steps of 1 to 10.
        presses = ",".join(f"{1000 + (index * 300)}:{button}" for index, button in enumerate(
            ["right", "right", "right", "left", "down", "left", "confirm", "up", "left"] + ["right"] * 8))
        lines = run_viewer(app, bn_trace, image, work, "buttons", "x4", presses, 13)
        set_lines = [line for line in lines if " set to " in line]
        expect(set_lines == [f"controls: {name} set to {value} by a button" for name, value in
                             [("Light", 55), ("Light", 60), ("Light", 65), ("Light", 60), ("Warmth", 4),
                              ("Warmth", 3)] + [("Warmth", value) for value in range(4, 11)]],
               "the buttons set:\n" + "\n".join(set_lines))
        expect(last_shown(lines) == (60, 10), "the last page shown:\n" + "\n".join(lines))

        # Where the rows are on the T5's page, from a run with no finger.
        lines = run_viewer(app, bn_trace, image, work, "rows", "t5", "", 0)
        rows = [ROWS.match(line) for line in lines]
        rows = [match for match in rows if match]
        expect(len(rows) == 1, "the viewer did not log its rows once:\n" + "\n".join(lines))
        width, height = int(rows[0].group(1)), int(rows[0].group(2))
        tops = [int(rows[0].group(3)), int(rows[0].group(5))]
        bottoms = [int(rows[0].group(4)), int(rows[0].group(6))]
        expect(width < height and tops[0] < bottoms[0] <= tops[1] < bottoms[1] <= height,
               f"the rows are not one below the other on the page: {rows[0].group(0)}")
        light, warmth = ((1000 * (top + bottom) // 2) // height for top, bottom in zip(tops, bottoms))

        # A finger on the T5: Light dragged past its track's end and then past
        # its start, Warmth tapped at the right edge, and Back touched.
        presses = (f"1000:drag/500/{light}/1000/{light}:300,2000:drag/900/{light}/0/{light}:300,"
                   f"3000:touch/1000/{warmth},4000:touch/990/10")
        lines = run_viewer(app, bn_trace, image, work, "finger", "t5", presses, 4)
        set_lines = [line for line in lines if " set to " in line or "back, to nothing" in line]
        expect(set_lines == ["controls: Light set to 100 by a finger", "controls: Light set to 0 by a finger",
                             "controls: Warmth set to 10 by a finger", "controls: back, to nothing"],
               "the finger set:\n" + "\n".join(set_lines))
        shown = [(int(match.group(1)), int(match.group(2))) for match in map(SHOWN.match, lines) if match]
        expect(shown == [(50, 5), (100, 5), (0, 5), (0, 10)],
               "the pages shown, not one at each lift:\n" + "\n".join(lines))
    except Failure as failure:
        print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print("The controls viewer's buttons and finger set its sliders as they should.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
