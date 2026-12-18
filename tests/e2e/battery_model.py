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
  - a record that does not show such a run fails, and the tool reports why:
    no charge done, USB power during the run, an end above the stop
    voltage, a voltage that does not fall, a count that disagrees with the
    currents, too short a run, and no file.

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

    def check_model(name: str, records: list[str], *options: str) -> None:
        result = run(name, records, *options)
        table = [line for line in result.stdout.splitlines() if "millivoltsAtTenths" in line]
        got = [int(word) for word in table[0].split("{")[1].split("}")[0].split(",")] if table else []
        near = len(got) == 11 and all(abs(a - b) <= 2 for a, b in zip(got, expected))
        check(result.returncode == 0 and ".capacityMah = 1000," in result.stdout and near, name, result)

    check_model("a whole run", [whole])
    check_model("a discharge before the charge", [FIRST + falling(0, 100) + charging() + DONE + falling(0, MINUTES)])
    check_model("a restart during the run", [full + falling(0, 400), FIRST + falling(401, MINUTES)])
    check_model("a count that wraps", [full + falling(0, MINUTES, count_from=32500)])
    check_model("from the start", [FIRST + falling(0, MINUTES)], "--from-start")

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
