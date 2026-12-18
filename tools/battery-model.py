#!/usr/bin/env python3
"""Works out a battery's model from a power check's record of one discharge.

The firmware shows how much charge a battery has left only on a device
whose port knows the battery (core::BatteryModel, core/power.h): how much
charge it gives from full until its voltage is too low, and its voltage
when each tenth of that charge is left. One run of the power check on a
device with a battery gauge measures both (docs/power.md, Measuring a
battery). This script reads the record of that run and prints the model as
the port's code has it.

The run begins at the last time the charger reported the charge done, or
at the last line on USB power after that, and ends at the record's last
line. The charge comes from the gauge's count of what left the battery
(counted_mah), which depends on none of the gauge's settings. Each voltage
is the median of the five lines around its point.

The script fails, and says why, if the record does not show such a run: no
charge done before it, USB power in the middle of it, a battery that did
not reach the voltage at which the check switches the device off, or
voltages that do not fall with the charge. It also compares the gauge's
count with the sum of the currents it measured, and fails if the two are
more than 5 percent apart.

Usage: tools/battery-model.py [--from-start] RECORD...
  RECORD is a file of /biblionaut-power on the card. Where the device
  started again during the run, name each file, in order.
  --from-start takes the record's first line on the battery as full, for a
  device whose charger does not report the charge done.
"""

from __future__ import annotations

import argparse
import re
import statistics
import sys
from dataclasses import dataclass
from pathlib import Path

INTERVAL = re.compile(r"^t=(\d+) usb=([01]) mv=(\d+) ")
GAUGE = re.compile(r"^t=(\d+) gauge ma=(-?\d+) .*\bcounted_mah=(-?\d+)\b")
STOP = re.compile(r"^power check: version .*, off under (\d+) mV")
USB = re.compile(r"^t=(\d+) USB power (connected|disconnected)$")
DONE = re.compile(r"^t=\d+ the charger reports the charge done$")

# The median of this many lines gives each voltage.
LINES_AROUND = 5
# How far the gauge's count may be from the sum of its currents, as a share
# of the count.
MOST_APART = 0.05
# The gauge's count has 16 bits, and wraps.
COUNTS = 65536


class Unusable(Exception):
    """The record does not show a discharge that gives a model."""


@dataclass
class Line:
    """A line of the record at its interval, with the gauge's after it."""

    seconds: int  # Since the start of its file.
    millivolts: int
    milliamps: int
    counted: int
    file: int


def discharge(paths: list[Path], from_start: bool) -> tuple[list[Line], int]:
    """Read the final discharge and its stop voltage. Track USB even when
    the gauge missed an interval or the cable came and went between lines."""
    run: list[Line] = []
    # A missing gauge reading at either end would shorten the discharge.
    # File numbers distinguish times that repeat after a restart.
    first: tuple[int, int] | None = None
    last: tuple[int, int] | None = None
    full = from_start
    on_battery = False
    reconnected: int | None = None
    stop = 0
    for number, path in enumerate(paths):
        stop = 0
        interval: tuple[int, int] | None = None
        for text in path.read_text(encoding="utf-8", errors="replace").splitlines():
            if found := STOP.match(text):
                stop = int(found[1])
            elif not from_start and DONE.match(text):
                # A later full charge supersedes any earlier discharge.
                full = True
                on_battery = False
                reconnected = None
                interval = None
                run.clear()
                first = last = None
            elif not full:
                continue
            elif found := USB.match(text):
                interval = None
                if found[2] == "disconnected":
                    on_battery = True
                elif on_battery and reconnected is None:
                    reconnected = int(found[1])
            elif found := INTERVAL.match(text):
                interval = None
                if found[2] == "1":
                    if on_battery and reconnected is None:
                        reconnected = int(found[1])
                else:
                    on_battery = True
                    interval = (int(found[1]), int(found[3]))
                    last = (number, interval[0])
                    if first is None:
                        first = last
            elif (found := GAUGE.match(text)) and interval is not None:
                if int(found[1]) == interval[0] and interval[1] != 0:
                    run.append(Line(*interval, int(found[2]), int(found[3]), number))
                interval = None
    if not full:
        raise Unusable("the charger never reports the charge done, so the run may not begin at full (--from-start)")
    if reconnected is not None:
        raise Unusable(f"USB power came back at t={reconnected}, during the run")
    if stop == 0:
        raise Unusable("the last record has no positive stop voltage")
    if len(run) < 10 * LINES_AROUND:
        raise Unusable(f"only {len(run)} lines on the battery after the charge was done")
    if (run[0].file, run[0].seconds) != first:
        raise Unusable("the discharge begins without a matching gauge reading")
    if run[-1].file != len(paths) - 1 or (run[-1].file, run[-1].seconds) != last:
        raise Unusable("the last record ends without a matching gauge reading")
    return run, stop


def counted_out(run: list[Line]) -> list[int]:
    """The charge out of the battery since the run's first line, at each."""
    out = [0]
    for before, line in zip(run, run[1:]):
        step = (line.counted - before.counted + COUNTS // 2) % COUNTS - COUNTS // 2
        out.append(out[-1] + step)
    return out


def summed(run: list[Line]) -> float:
    """The same over the whole run, summed from the gauge's currents."""
    total = 0.0
    for before, line in zip(run, run[1:]):
        if line.file == before.file:
            total -= line.milliamps * (line.seconds - before.seconds) / 3600
    return total


def voltage_at(run: list[Line], at: int) -> int:
    """The median voltage of the lines around line `at`."""
    begin = max(0, min(at - LINES_AROUND // 2, len(run) - LINES_AROUND))
    return round(statistics.median(line.millivolts for line in run[begin : begin + LINES_AROUND]))


def model(run: list[Line], stop: int) -> tuple[int, list[int]]:
    """The capacity, and the voltage at 0%, 10% and so on to 100%."""
    out = counted_out(run)
    capacity = out[-1]
    if capacity <= 0:
        raise Unusable("the gauge counted no charge out of the battery")
    if run[-1].millivolts >= stop:
        raise Unusable(f"the run ends at {run[-1].millivolts} mV, and the check switches off under {stop} mV")
    currents = summed(run)
    if abs(currents - capacity) > MOST_APART * capacity:
        raise Unusable(f"the gauge counted {capacity} mAh, and its currents come to {currents:.0f} mAh")
    voltages = []
    for tenth in range(11):
        wanted = capacity * (10 - tenth) / 10
        at = min(range(len(run)), key=lambda index: abs(out[index] - wanted))
        voltages.append(voltage_at(run, at))
    for tenth in range(10):
        if voltages[tenth] >= voltages[tenth + 1]:
            raise Unusable(
                f"the voltage does not fall with the charge: {voltages[tenth]} mV with {tenth * 10}% left, "
                f"{voltages[tenth + 1]} mV with {tenth * 10 + 10}%"
            )
    return capacity, voltages


def main() -> int:
    parser = argparse.ArgumentParser(description="Works out a battery's model from a power check's record.")
    parser.add_argument("records", nargs="+", type=Path, metavar="RECORD")
    parser.add_argument("--from-start", action="store_true", help="the record's first line on the battery is full")
    options = parser.parse_args()
    try:
        run, stop = discharge(options.records, options.from_start)
        capacity, voltages = model(run, stop)
    except (OSError, Unusable) as error:
        print(f"battery-model: {error}", file=sys.stderr)
        return 1
    mean = statistics.fmean(line.milliamps for line in run)
    print(f"The battery gave {capacity} mAh over {len(run)} lines, at {-mean:.0f} mA on average,")
    print(f"from {run[0].millivolts} mV to {run[-1].millivolts} mV.")
    print()
    print("    .capacityMah = " + str(round(capacity, -1)) + ",")
    print("    .millivoltsAtTenths = {" + ", ".join(str(voltage) for voltage in voltages) + "},")
    return 0


if __name__ == "__main__":
    sys.exit(main())
