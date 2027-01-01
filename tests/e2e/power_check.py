#!/usr/bin/env python3
"""Tests the power check (checks/power_check.h) in the desktop application.
CTest runs it.

On a device, the power check records how the device uses its battery. Here it
runs with a simulated battery and gauge, whose readings the test sets, and
writes its record into a folder that represents the card. The test parses the
record with its own regular expressions, which share no code with the check, and
compares the record with the diagnostic stream.

Four runs share the card:

- The first has button presses, and writes the first file.
- The second writes the next file, and sends the end of the first file on the
  stream.
- The third turns pages in every other phase, with a battery that reads low, so
  the check shows a black screen and switches the device off.
- The fourth keeps the processor idle and busy for alternate lines.

usage: power_check.py APP BN_TRACE WORK_DIR
"""

from __future__ import annotations

import re
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Keeps Python from writing compiled copies of the tests' modules.

from support import Failure, expect, log_lines, run_application  # noqa: E402

INTERVAL = re.compile(r"t=(\d+) usb=([01]) mv=(\d+) lo=(\d+) hi=(\d+) asleep_ms=(\d+) awake_ms=(\d+) sleeps=(\d+) "
                      r"turns=(\d+) turn_gap_us=(\d+) reads=(\d+) read_gap_us=(\d+) unsettled=(\d+) events=(\d+) "
                      r"refreshes=(\d+)$")
EVENT = re.compile(r"t=(\d+) (press|release|hold) (back|confirm|left|right|up|down|power), received by the loop "
                   r"(\d+) us after the reading that first showed it$")
REFRESH = re.compile(r"t=(\d+) refresh (\d+) took (\d+) us$")
GAUGE = re.compile(r"t=(\d+) gauge ma=(-?\d+) lo=(-?\d+) hi=(-?\d+) readings=(\d+) mah=(\d+) full_mah=(\d+) "
                   r"percent=(\d+) counted_mah=(-?\d+) level=(-|\d+)$")
LOAD = re.compile(r"t=(\d+) the check (keeps the processor busy|leaves the processor idle) from now$")
PHASE = re.compile(r"t=(\d+) the check turns (a page every 250 ms|no pages) from now$")


def run_power_check(app: str, card: Path, capture: Path, milliseconds: int,
                    **settings: object) -> tuple[int, float, str]:
    """Runs the desktop application with the power check. Returns its exit
    status, its running time in seconds, and its output.
    """
    began = time.monotonic()
    result = run_application(app, milliseconds, BN_SERIAL_OUT=capture, BN_STORAGE=card, BN_DISPLAY_SPEED=20,
                             BN_POWER_CHECK_LINE_MS=1000, BN_POWER_CHECK_AWAKE_MS=0, **settings)
    return result.returncode, time.monotonic() - began, result.stdout.decode("utf-8", "replace")


def file_lines(path: Path) -> list[str]:
    data = path.read_bytes()
    expect(data.endswith(b"\n"), f"{path.name} does not end with a newline: {data[-80:]!r}")
    return data.decode("ascii").splitlines()


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    app, trace_tool = (str(Path(argument).resolve()) for argument in sys.argv[1:3])
    work = Path(sys.argv[3]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    card = work / "card"
    card.mkdir(parents=True)
    capture = work / "capture.bin"
    folder = card / "biblionaut-power"

    try:
        # The first run: on battery, with two button presses and a line every
        # second. The rate of the application's turns depends on the computer,
        # so the test gives the run more time if it has not written its lines.
        lines: list[str] = []
        version = ""
        for milliseconds in (4_500, 12_000, 40_000):
            shutil.rmtree(folder, ignore_errors=True)
            code, _, printed = run_power_check(app, card, capture, milliseconds, BN_POWER_CHECK="light",
                                               BN_BATTERY_MV="3987", BN_BATTERY_MA="-38", BN_ON_BATTERY="1",
                                               BN_INPUT="400:down,1500:back:700")
            expect(code == 0, f"the desktop application exited with {code}")
            version = re.match(r"Biblionaut (\S+) \(desktop\)", printed)[1]
            lines = file_lines(folder / "0001.log") if (folder / "0001.log").exists() else []
            if sum(1 for line in lines if INTERVAL.match(line)) >= 3:
                break
        said = "\n".join(lines)
        expect(sorted(path.name for path in folder.iterdir()) == ["0001.log"],
               f"the power check wrote the files {list(folder.iterdir())}")
        expect(lines[0] == f"power check: version {version}, build light, started by power on, a line every 1 s, "
                           "off under 3400 mV", f"the power check's first line is wrong:\n{said}")

        intervals = [INTERVAL.match(line) for line in lines if INTERVAL.match(line)]
        expect(len(intervals) >= 3, f"the power check wrote fewer than three interval lines:\n{said}")
        times = [int(line[1]) for line in intervals]
        expect(times == sorted(set(times)) and times[0] >= 1, f"the interval lines' times should increase: {times}")
        for line in intervals:
            expect(line[2] == "0" and line[3] == line[4] == line[5] == "3987",
                   f"the line should report battery power at the voltage the test set: {line[0]}")
            # The desktop does not sleep, but its loop does turn.
            expect(line[6] == "0" and line[8] == "0" and int(line[7]) > 0 and int(line[9]) > 0 and int(line[10]) > 0,
                   f"the line should report no sleep and some turns of the loop: {line[0]}")

        events = [EVENT.match(line) for line in lines if EVENT.match(line)]
        seen = [(event[2], event[3]) for event in events]
        expect(seen == [("press", "down"), ("release", "down"), ("press", "back"), ("hold", "back"),
                        ("release", "back")], f"the power check logged the button events {seen}\n{said}")
        expect(sum(int(line[14]) for line in intervals) <= len(events),
               f"the interval lines count more button events than the power check logged:\n{said}")
        refreshes = [REFRESH.match(line) for line in lines if REFRESH.match(line)]
        expect(len(refreshes) >= 2 and [int(r[2]) for r in refreshes] == list(range(1, len(refreshes) + 1)) and
               all(int(r[3]) > 0 for r in refreshes),
               f"the power check did not log the refresh of the first picture and of each press:\n{said}")
        # A gauge line must follow each interval line. The check reads the gauge
        # once a second, as often as it writes interval lines here.
        for at, line in enumerate(lines):
            if INTERVAL.match(line):
                gauge = GAUGE.match(lines[at + 1]) if at + 1 < len(lines) else None
                expect(gauge is not None and gauge[1] == INTERVAL.match(line)[1],
                       f"no gauge line, or the wrong one, follows {line!r}:\n{said}")
                expect(gauge[2] == gauge[3] == gauge[4] == "-38" and int(gauge[5]) >= 1 and gauge[6] == "1000" and
                       gauge[7] == "2000" and gauge[8] == "50" and gauge[9] == "0" and gauge[10] == "84",
                       f"the gauge line should report the current the test set, as drawn, the charges and "
                       f"percentage that the desktop's gauge counts, and the level that the desktop's model of its "
                       f"battery gives at 3987 mV: {gauge[0]}")
        for line in lines[1:]:
            expect(bool(INTERVAL.match(line) or GAUGE.match(line) or EVENT.match(line) or REFRESH.match(line)),
                   f"the power check wrote a line that this test does not recognize: {line!r}")

        # The stream carries the file's lines, each timed line after `power: `.
        streamed = log_lines(trace_tool, capture)
        expect(streamed[0] == lines[0], f"the stream's first line differs from the file's: {streamed[:2]}")
        expect([line[len("power: "):] for line in streamed if line.startswith("power: t=")] == lines[1:],
               "the stream should carry every line of the file")

        # The second run writes the next file, and sends the end of the first
        # file on the stream.
        code, _, _ = run_power_check(app, card, capture, 1_500, BN_POWER_CHECK="awake", BN_BATTERY_MV="4100")
        expect(code == 0, f"the second run exited with {code}")
        expect(sorted(path.name for path in folder.iterdir()) == ["0001.log", "0002.log"],
               f"the files after a second run are {list(folder.iterdir())}")
        expect(file_lines(folder / "0001.log") == lines, "the second run should leave the first file unchanged")
        second = file_lines(folder / "0002.log")
        expect(second[0] == f"power check: version {version}, build awake, started by power on, a line every 1 s, "
                            "off under 3400 mV", f"the second file's first line is wrong: {second[0]}")
        streamed = log_lines(trace_tool, capture)
        expect("power check: the last lines of /biblionaut-power/0001.log:" in streamed,
               f"the stream should name the file whose lines follow:\n" + "\n".join(streamed))
        kept = [line[len("power: | "):] for line in streamed if line.startswith("power: | ")]
        expect(len(kept) >= 3 and kept == lines[len(lines) - len(kept):],
               f"the stream should carry the end of the first file, whole lines only:\n{kept}\nof\n{said}")

        # The third run turns pages in every other phase of a second, and its
        # battery reads low. After three lines, the check logs the low battery,
        # shows a black screen, and switches off. On the desktop, that ends the
        # program long before its time limit.
        code, took, _ = run_power_check(app, card, capture, 60_000, BN_POWER_CHECK="clock", BN_BATTERY_MV="3350",
                                        BN_ON_BATTERY="1", BN_POWER_CHECK_TURN_MS="250", BN_POWER_CHECK_PHASE_MS="1000")
        expect(code == 0, f"the run that switches itself off exited with {code}")
        expect(took < 45, f"it should have switched off after three lines, not run for {took:.0f} s")
        third = file_lines(folder / "0003.log")
        expect(third[1] == "power check: alternately 1 s with no page turns and 1 s with a page turned every 250 ms",
               f"the third file's second line should describe the phases:\n{third}")
        low = [line for line in third if INTERVAL.match(line)]
        expect(len(low) == 3 and all(INTERVAL.match(line)[3] == "3350" for line in low),
               f"the third file should have three interval lines at 3350 mV:\n{third}")
        # Without a gauge, the check finds the level from the voltage alone,
        # which is below the lowest voltage of the battery's model here.
        for line in low:
            after = third[third.index(line) + 1]
            expect(after == f"t={INTERVAL.match(line)[1]} battery level=0",
                   f"the battery's level should follow {line!r}, not {after!r}")
        phases = [PHASE.match(line) for line in third if PHASE.match(line)]
        expect(len(phases) >= 2 and all(phase[2] == ("a page every 250 ms" if at % 2 == 0 else "no pages")
                                        for at, phase in enumerate(phases)) and
               [int(phase[1]) for phase in phases] == sorted({int(phase[1]) for phase in phases}),
               f"the third file should record phases with page turns and without, in turn, from the first second:"
               f"\n{third}")
        first_turns = third.index(phases[0][0])
        expect(any(REFRESH.match(line) for line in third[first_turns:]),
               f"the third file should record refreshes once pages turn:\n{third}")
        expect(re.match(r"t=\d+ the battery has read too low on 3 lines in a row: the check shows a black screen and "
                        r"switches the device off$", third[-1]) is not None,
               f"the third file's last line should report the black screen and the switch-off: {third[-1]!r}")

        # The fourth run alternates a line with the processor idle and a line
        # with it busy. The desktop only records the two loads.
        fourth: list[str] = []
        for milliseconds in (3_500, 12_000, 40_000):
            (folder / "0004.log").unlink(missing_ok=True)
            code, _, _ = run_power_check(app, card, capture, milliseconds, BN_POWER_CHECK="awake", BN_ON_BATTERY="1",
                                         BN_POWER_CHECK_BUSY_LINES="1", BN_POWER_CHECK_IDLE_LINES="1")
            expect(code == 0, f"the run with a busy processor exited with {code}")
            fourth = file_lines(folder / "0004.log")
            if sum(1 for line in fourth if INTERVAL.match(line)) >= 3:
                break
        expect(fourth[1] == "power check: on the battery, in turn 1 lines with the processor idle and 1 with it kept "
                            "busy", f"the fourth file's second line should describe the load:\n{fourth}")
        changes = [LOAD.match(line) for line in fourth if LOAD.match(line)]
        intervals_read = [INTERVAL.match(line)[1] for line in fourth if INTERVAL.match(line)]
        expect(len(changes) >= 3 and [change[1] for change in changes] == intervals_read and
               all(change[2] == ("keeps the processor busy" if at % 2 == 0 else "leaves the processor idle")
                   for at, change in enumerate(changes)),
               f"the fourth file should record a change of the load at each interval line:\n{fourth}")

        # The application must reject settings that it cannot parse, before the
        # check writes a file.
        code, _, _ = run_power_check(app, card, capture, 100, BN_POWER_CHECK="asleep")
        expect(code == 2, f"the application should exit with 2 for an unknown mode, not {code}")
        code, _, _ = run_power_check(app, card, capture, 100, BN_POWER_CHECK="light", BN_POWER_CHECK_STOP_MV="low")
        expect(code == 2, f"the application should exit with 2 for a stop voltage that is not a number, not {code}")
        expect(sorted(path.name for path in folder.iterdir()) == ["0001.log", "0002.log", "0003.log", "0004.log"],
               "a rejected run should write no file")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"the power check kept a record of {len(intervals)} lines, {len(events)} button events and "
          f"{len(refreshes)} refreshes; sent the end of it on the stream at the next start; and switched off on a low "
          "battery")
    return 0


if __name__ == "__main__":
    sys.exit(main())
