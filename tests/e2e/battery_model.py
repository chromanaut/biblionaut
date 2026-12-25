#!/usr/bin/env python3
"""End-to-end check of tools/battery-model.py, run by CTest.

tools/battery-model.py works out a battery's model from a power check's
record. This test writes records of made-up batteries, in the form that
checks/src/power_check.cpp writes them, and checks what the tool promises:

  - a discharge from the charge done to the stop voltage gives the battery's
    capacity, and its voltage at each tenth of it, whatever came before the
    charge was done, across a restart of the device, and where the gauge's
    count wraps;
  - with --from-start, a record with no charge done gives the same;
  - on a device that cannot tell whether USB power is present, the run
    begins when the current turns, and a current into the battery ends it;
  - with --capacity, a record without a gauge's count gives the voltage at
    each tenth of the time;
  - where the check kept the processor busy for part of the time, the tool
    gives the voltages of the idle phases, with a count and without, and
    across a restart, and leaves out a level that came from the voltage;
  - the tool prints how far the firmware's level was from the charge left;
  - a record that does not show such a run fails, and the tool reports why:
    no charge done, USB power during the run, an end above the stop
    voltage, a voltage that does not fall, a count that disagrees with the
    currents, too short a run, a device that slept, a record that needs
    --capacity or does not, and no file.

  battery_model.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

FIRST = "power check: version 0.1.0-dev, build awake, started by power on, a line every 60 s, off under 3400 mV\n"
DONE = "t=240 the charger reports the charge done\n"
# The battery: 60 mA for 1,000 minutes, 1 mAh a line, from 4,100 mV to 3,399 mV.
MINUTES = 1000


def lines(minute: int, usb: bool, millivolts: int, milliamps: int, counted: int) -> str:
    """One interval's two lines."""
    count = (counted + 32768) % 65536 - 32768
    return (
        f"t={minute * 60} usb={int(usb)} mv={millivolts} lo={millivolts} hi={millivolts} asleep_ms=0 "
        "awake_ms=60000 sleeps=0 turns=6000 turn_gap_us=10500 reads=6000 read_gap_us=10500 unsettled=0 events=0 "
        "refreshes=0\n"
        f"t={minute * 60} gauge ma={milliamps} lo={milliamps} hi={milliamps} readings=60 mah=1000 full_mah=3000 "
        f"percent=33 counted_mah={count} level=-\n"
    )


def charging() -> str:
    """Four minutes on USB power, at a voltage that must not count."""
    return "".join(lines(minute, True, 4190, 200, 500) for minute in range(1, 5))


def falling(first: int, last: int, milliamps: int = -60, count_from: int = 500) -> str:
    """The battery's minutes from `first` to `last` since it was full."""
    return "".join(
        lines(5 + minute, False, 4100 - round(minute * 701 / MINUTES), milliamps, count_from + minute)
        for minute in range(first, last + 1)
    )


def bare(minute: int, usb: bool, millivolts: int, level: str = "-", asleep: int = 0) -> str:
    """One interval's lines on a device whose gauge counts no charge."""
    return (
        f"t={minute * 60} usb={int(usb)} mv={millivolts} lo={millivolts - 5} hi={millivolts + 5} asleep_ms={asleep} "
        f"awake_ms={60000 - asleep} sleeps=0 turns=6000 turn_gap_us=10500 reads=6000 read_gap_us=10500 unsettled=0 "
        "events=0 refreshes=0\n"
        f"t={minute * 60} battery level={level}\n"
    )


def bare_falling(first: int, last: int, start: int = 5, asleep: int = 0) -> str:
    """The same battery's minutes on such a device. Its level reads 10
    percent too much from 60% to 41%, and is right otherwise."""
    out = []
    for minute in range(first, last + 1):
        left = round(100 * (1 - minute / MINUTES))
        out.append(bare(start + minute, False, 4100 - round(minute * 701 / MINUTES),
                        str(left + 10 if 41 <= left <= 60 else left), asleep))
    return "".join(out)


# The same battery under a check that keeps the processor busy for 25 lines
# of every 30: 40 mA with the processor idle and 100 mA with it busy, for
# which the battery reads `sag` mV less, and a third of that less for the
# first minute after it. Its level is right while the processor is idle, and
# 20 percent too low while it is busy.
IDLE_LINES, BUSY_LINES = 5, 25


def busy_run(counts: bool, sag: int, restart_after: int | None = None, percent: bool = False) -> list[str]:
    files, text, line, minute, used, since_busy = [], "", 0, 5, 0.0, 99
    busy = nearly_empty = False
    low = 0
    while low < 3:
        full = 4100 - used * 701 / 1000
        millivolts = round(full - (sag if busy else sag / 3 if since_busy == 1 else 0))
        milliamps = -100 if busy else -40
        level = max(round(100 * (1 - used / 1000)) - (20 if busy else 0), 0)
        if counts:
            text += lines(minute, False, millivolts, milliamps, round(used)).replace("level=-", f"level={level}")
        else:
            text += bare(minute, False, millivolts, f"{level}")
            if percent:
                text = text.replace(" battery level=", f" battery percent={level} level=")
        nearly_empty = nearly_empty or millivolts < 3400
        low = low + 1 if millivolts < 3400 and not busy else 0
        line += 1
        now = not nearly_empty and line % (IDLE_LINES + BUSY_LINES) >= IDLE_LINES
        if now != busy:
            busy = now
            text += (f"t={minute * 60} the check " +
                     ("keeps the processor busy" if busy else "leaves the processor idle") + " from now\n")
            since_busy = 0
        since_busy += 1
        if len(files) == 0 and line == restart_after:
            files, text, line, minute, busy, since_busy = [text], FIRST, 0, 0, False, 1
        minute += 1
        used += (100 if busy else 40) / 60
    return [*files, text]


def main() -> int:
    tools, work = Path(sys.argv[1]), Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    failures = 0

    def run(name: str, records: list[str], *options: str) -> subprocess.CompletedProcess[str]:
        paths = []
        for number, text in enumerate(records):
            path = work / f"{name}-{number}.log"
            path.write_text(text, encoding="utf-8")
            paths.append(str(path))
        return subprocess.run(
            [sys.executable, str(tools / "battery-model.py"), *options, *paths],
            capture_output=True, text=True, check=False,
        )

    def check(condition: bool, what: str, result: subprocess.CompletedProcess[str]) -> None:
        nonlocal failures
        if not condition:
            failures += 1
            print(f"FAILED: {what}\n  exit {result.returncode}\n{result.stdout}{result.stderr}", file=sys.stderr)

    full = FIRST + charging() + DONE
    whole = full + falling(0, MINUTES)
    # The voltage falls by 70.1 mV a tenth. At the two ends, the median of
    # the last five lines is two lines in from the end.
    expected = [3400, 3469, 3539, 3609, 3679, 3750, 3820, 3890, 3960, 4030, 4099]

    def check_model(name: str, records: list[str], *options: str,
                    within: int = 4) -> subprocess.CompletedProcess[str]:
        result = run(name, records, *options)
        table = [line for line in result.stdout.splitlines() if "millivoltsAtTenths" in line]
        got = [int(word) for word in table[0].split("{")[1].split("}")[0].split(",")] if table else []
        near = len(got) == 11 and all(abs(a - b) <= within for a, b in zip(got, expected))
        check(result.returncode == 0 and ".capacityMah = 1000," in result.stdout and near, name, result)
        return result

    check_model("a whole run", [whole])
    check_model("a discharge before the charge", [FIRST + falling(0, 100) + charging() + DONE + falling(0, MINUTES)])
    check_model("a restart during the run", [full + falling(0, 400), FIRST + falling(401, MINUTES)])
    check_model("a count that wraps", [full + falling(0, MINUTES, count_from=32500)])
    check_model("from the start", [FIRST + falling(0, MINUTES)], "--from-start")

    # A device that cannot tell whether USB power is present: usb=0 throughout.
    # It charges, rests on the cable once the charge is done, and is unplugged.
    unseen = FIRST + "".join(lines(minute, False, 4190, 200, 500) for minute in range(1, 4)) + DONE
    unseen += "".join(lines(minute, False, 4180, 0, 500) for minute in range(4, 5))
    check_model("USB power that the device cannot see", [unseen + falling(0, MINUTES)])

    # A device whose gauge counts nothing, which needs its capacity given.
    bare_full = FIRST + "".join(bare(minute, True, 4190) for minute in range(1, 5)) + DONE
    check_model("a run without a count", [bare_full + bare_falling(0, MINUTES)], "--capacity", "1000")
    check_model("a run without a count from the start", [FIRST + bare_falling(0, MINUTES)],
                "--capacity", "1000", "--from-start")
    check_model("a restart without a count",
                [bare_full + bare_falling(0, 400), FIRST + bare_falling(401, MINUTES, start=-399)],
                "--capacity", "1000")
    result = run("the level", [bare_full + bare_falling(0, MINUTES)], "--capacity", "1000")
    check("lasted 16.7 hours, which is 60 mA if it gave 1000 mAh" in result.stdout, "the time a run took", result)
    check("level was at most 10 percent away: it read 70% with 60% left" in result.stdout, "the level's error", result)
    result = run("no level", [whole])
    check("level was" not in result.stdout, "a record without levels", result)

    # A check that keeps the processor busy for most of the time. Without a count, the last minutes with the processor
    # idle count for more than the charge they use, which puts the voltages out by up to 2 percent of the charge, 14 mV.
    begin, *_ = busy_run(True, 60)
    result = check_model("a busy processor", [full + begin])
    check("level was at most 0 percent away" in result.stdout, "the level of a count, with a busy processor", result)
    begin, rest = busy_run(True, 60, restart_after=100)
    check_model("a restart while the processor is busy", [full + begin, rest])
    begin, *_ = busy_run(False, 10)
    result = check_model("a busy processor without a count", [bare_full + begin], "--capacity", "1000", within=14)
    check("level was" not in result.stdout, "a level from the voltage, with a busy processor", result)
    begin, *_ = busy_run(False, 10, percent=True)
    result = check_model("a busy processor and a gauge's percentage", [bare_full + begin], "--capacity", "1000",
                         within=14)
    check("level was at most 2 percent away" in result.stdout, "a gauge's level, with a busy processor", result)

    def check_fails(name: str, records: list[str], why: str, *options: str) -> None:
        result = run(name, records, *options)
        check(result.returncode == 1 and why in result.stderr and result.stdout == "", name, result)

    check_fails("no charge done", [FIRST + charging() + falling(0, MINUTES)], "never reports the charge done")
    check_fails(
        "USB power during the run",
        [full + falling(0, 500) + lines(506, True, 3800, 200, 1000) + falling(502, MINUTES)],
        "USB power came back at t=30360",
    )
    events = "t=30305 USB power connected\nt=30315 USB power disconnected\n"
    check_fails("USB between lines", [full + falling(0, 500) + events + falling(501, MINUTES)],
                "USB power came back at t=30305")
    unread = "t=30360 usb=1 mv=3800 lo=3800 hi=3800\nt=30360 gauge unread\n"
    check_fails("USB without a gauge reading", [full + falling(0, 500) + unread + falling(502, MINUTES)],
                "USB power came back at t=30360")
    check_model("a fresh charge after USB returned", [full + falling(0, 500) + events + full + falling(0, MINUTES)])
    check_fails("missing header", [DONE + falling(0, 500)], "no positive stop voltage")
    check_fails("disabled stop", [whole.replace("3400 mV", "0 mV")], "no positive stop voltage")
    check_fails("missing header after restart", [full + falling(0, 500), falling(501, MINUTES)],
                "no positive stop voltage")
    check_fails("empty restart", [whole, FIRST], "without a matching gauge reading")
    first = "t=300 usb=0 mv=4100 lo=4100 hi=4100\nt=300 gauge unread\n"
    missing_start = "begins without a matching gauge reading"
    check_fails("unread first gauge", [full + first + falling(1, MINUTES)], missing_start)
    check_fails("unread first gauge from start", [FIRST + first + falling(1, MINUTES)], missing_start, "--from-start")
    check_fails("first gauge missed before restart", [full + first, FIRST + falling(0, MINUTES)], missing_start)
    check_model("fresh charge after a missed reading", [full + first + full + falling(0, MINUTES)])
    middle = "t=30300 usb=0 mv=3750 lo=3750 hi=3750\nt=30300 gauge unread\n"
    check_model("unread gauge inside a run", [full + falling(0, 499) + middle + falling(501, MINUTES)])
    check_fails("unread last voltage", [whole + lines(1006, False, 0, -60, 1501)], "without a matching gauge reading")
    check_fails("missing last gauge", [whole + "t=60360 usb=0 mv=3398 lo=3398 hi=3398\n"],
                "without a matching gauge reading")
    check_fails("an end above the stop voltage", [full + falling(0, 900)], "the check switches off under 3400 mV")
    flat = "".join(lines(5 + minute, False, 3399, -60, minute) for minute in range(MINUTES))
    check_fails("a voltage that does not fall", [full + flat], "does not fall with the charge")
    check_fails("currents that disagree", [full + falling(0, MINUTES, milliamps=-70)], "its currents come to 1167 mAh")
    check_fails("a short run", [full + falling(980, MINUTES)], "only 21 lines on the battery")

    check_fails("charging that the device cannot see",
                [unseen + falling(0, 500) + lines(506, False, 3900, 200, 1000) + falling(502, MINUTES)],
                "USB power came back at t=30360")
    check_fails("no count and no capacity", [bare_full + bare_falling(0, MINUTES)], "give the battery's capacity")
    check_fails("a capacity beside a count", [whole], "leave --capacity out", "--capacity", "1000")
    check_fails("a device that slept", [bare_full + bare_falling(0, MINUTES, asleep=50000)],
                "the device slept before t=300", "--capacity", "1000")
    check_model("sleep before the charge",
                [FIRST + DONE + bare_falling(0, 100, asleep=50000) + bare_full + bare_falling(0, MINUTES)],
                "--capacity", "1000")
    check_fails("no count, and an end above the stop voltage", [bare_full + bare_falling(0, 900)],
                "the check switches off under 3400 mV", "--capacity", "1000")

    missing = subprocess.run(
        [sys.executable, str(tools / "battery-model.py"), str(work / "none.log")],
        capture_output=True, text=True, check=False,
    )
    check(missing.returncode == 1 and "none.log" in missing.stderr, "no file", missing)

    if failures == 0:
        print("battery-model.py: every check passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
