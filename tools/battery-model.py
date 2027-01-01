#!/usr/bin/env python3
"""Calculates a battery's model from a power check's record of one discharge.

The script prints the model in the form that the port's code needs
(core::BatteryModel, core/power.h). docs/battery-calibration.md explains how to
make the record.

The run begins when the charger last reported the charge done, or at the last
line on USB power after that, and ends at the record's last line. If the device
cannot detect USB power, the run begins at the first line with a current out of
the battery.

The charge comes from the gauge's count (counted_mah), which does not depend on
the gauge's settings. Without a count, give the battery's capacity with
--capacity. The script then assumes that the charge falls evenly with time.

A busy processor (BN_POWER_CHECK_BUSY) lowers the battery's voltage. The script
therefore uses only the voltages that the check measured after the processor had
been idle for two minutes, and interpolates between them.

The script fails, and prints the reason, if the record does not show such a run,
if the device slept in a run with --capacity, if the voltages do not fall with
the charge, or if the gauge's count and the sum of its currents differ by more
than 5 percent.

If the record has the firmware's level, the script also prints the largest
difference between that level and the charge left. It leaves out a level that
comes from the voltage alone in a run with a busy processor, whose load changes
that level.

Usage: tools/battery-model.py [--from-start] [--capacity MAH] RECORD...
  RECORD is a file of /biblionaut-power on the card. If the device started
  again during the run, name each file, in order.
  --from-start assumes that the battery was full at the record's first line on
  battery power, for a device that does not report the charge done.
  --capacity gives the battery's capacity, for a device whose gauge counts no
  charge, or that has no gauge.
"""

from __future__ import annotations

import argparse
import re
import statistics
import sys
from dataclasses import dataclass
from pathlib import Path

INTERVAL = re.compile(r"^t=(\d+) usb=([01]) mv=(\d+) ")
ASLEEP = re.compile(r"\basleep_ms=(\d+)\b")
GAUGE = re.compile(r"^t=(\d+) gauge ma=(-?\d+) .*\bcounted_mah=(-?\d+)\b")
LEVEL = re.compile(r"^t=(\d+) (gauge|battery) (.* )?level=(\d+)$")
STOP = re.compile(r"^power check: version .*, off under (\d+) mV")
USB = re.compile(r"^t=(\d+) USB power (connected|disconnected)$")
DONE = re.compile(r"^t=\d+ the charger reports the charge done$")
LOAD = re.compile(r"^t=(\d+) the check (keeps the processor busy|leaves the processor idle) from now$")

# Each voltage is the median of this many lines, or of fewer if the processor
# was not idle for as long.
LINES_AROUND = 5
# The voltage rises for a while after a load, so the script ignores it until the
# processor has been idle for this many seconds.
SETTLES_IN = 120
# The largest accepted difference between the gauge's count and the sum of its
# currents, as a share of the count.
MOST_APART = 0.05
# The gauge's count has 16 bits, and wraps.
COUNTS = 65536


class Unusable(Exception):
    """The record does not show a discharge that gives a model."""


@dataclass
class Line:
    """A line that the check writes at each interval, with the gauge's line and
    the level that belong to it."""

    seconds: int  # Since the start of its file.
    millivolts: int
    file: int
    milliamps: int = 0  # From the gauge, if it counts charge.
    counted: int = 0
    level: int | None = None  # The firmware's level.
    from_voltage: bool = False  # Whether the level is from the voltage alone.
    settled: bool = True  # Whether the voltage is that of an idle processor.


def discharge(paths: list[Path], from_start: bool, counts: bool) -> tuple[list[Line], int]:
    """Returns the lines of the last discharge, and its stop voltage.

    Detects USB power even if the gauge missed an interval, or if someone
    connected and disconnected the cable between two lines. With `counts`, each
    line needs the gauge's count. Without it, each line needs a voltage."""
    run: list[Line] = []
    gauge_seen = False
    slept: int | None = None
    # A missing gauge reading at either end would shorten the discharge.
    # File numbers distinguish times that repeat after a restart.
    first: tuple[int, int] | None = None
    last: tuple[int, int] | None = None
    full = from_start
    on_battery = False
    reconnected: int | None = None
    stop = 0
    busy = False
    idle_since: int | None = None  # None: the processor has not been busy.

    def settled(seconds: int) -> bool:
        return not busy and (idle_since is None or seconds - idle_since >= SETTLES_IN)

    for number, path in enumerate(paths):
        stop = 0
        # A start of the device leaves the processor idle.
        if busy or idle_since is not None:
            busy, idle_since = False, 0
        interval: tuple[int, int] | None = None
        for text in path.read_text(encoding="utf-8", errors="replace").splitlines():
            if found := STOP.match(text):
                stop = int(found[1])
            elif not from_start and DONE.match(text):
                # A later full charge supersedes any earlier discharge.
                full = True
                on_battery = False
                reconnected = slept = None
                interval = None
                run.clear()
                first = last = None
            elif found := LOAD.match(text):
                busy = found[2] == "keeps the processor busy"
                idle_since = int(found[1])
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
                    if not counts and interval[1] != 0:
                        if slept is None and (asleep := ASLEEP.search(text)) and int(asleep[1]) != 0:
                            slept = interval[0]
                        run.append(Line(*interval, number, settled=settled(interval[0])))
            elif (found := GAUGE.match(text)) and interval is not None:
                gauge_seen = True
                milliamps = int(found[2])
                if counts and int(found[1]) == interval[0] and interval[1] != 0:
                    if milliamps >= 0 and not run:
                        # USB power still runs the device, which cannot detect it.
                        first = last = None
                    else:
                        if milliamps > 0 and reconnected is None:
                            reconnected = interval[0]
                        run.append(Line(*interval, number, milliamps, int(found[3]), settled=settled(interval[0])))
                interval = None
            if (found := LEVEL.match(text)) and run and (run[-1].file, run[-1].seconds) == (number, int(found[1])):
                run[-1].level = int(found[4])
                run[-1].from_voltage = found[2] == "battery" and found[3] is None
    if not counts and gauge_seen:
        raise Unusable("the gauge counted the charge in this record, so leave --capacity out")
    if not full:
        raise Unusable("the charger never reports the charge done, so the run may not begin at full (--from-start)")
    if reconnected is not None:
        raise Unusable(f"USB power came back at t={reconnected}, during the run")
    if slept is not None:
        raise Unusable(f"the device slept before t={slept}, so its load was not steady (build the check with "
                       "BN_POWER_CHECK=awake)")
    if stop == 0:
        raise Unusable("the last record has no positive stop voltage")
    if counts and not run and last is not None and not gauge_seen:
        raise Unusable("no gauge counted the charge in this record: give the battery's capacity (--capacity)")
    if len(run) < 10 * LINES_AROUND:
        raise Unusable(f"only {len(run)} lines on the battery after the charge was done")
    what = "matching gauge reading" if counts else "reading of the voltage"
    if (run[0].file, run[0].seconds) != first:
        raise Unusable(f"the discharge begins without a {what}")
    if run[-1].file != len(paths) - 1 or (run[-1].file, run[-1].seconds) != last:
        raise Unusable(f"the last record ends without a {what}")
    return run, stop


def counted_out(run: list[Line]) -> list[int]:
    """Returns the charge that had left the battery at each line, in mAh, by the
    gauge's count."""
    out = [0]
    for before, line in zip(run, run[1:]):
        step = (line.counted - before.counted + COUNTS // 2) % COUNTS - COUNTS // 2
        out.append(out[-1] + step)
    return out


def elapsed(run: list[Line]) -> list[int]:
    """Returns the seconds from the run's first line to each line. The time
    between two files, while the device started again, is unknown and counts as
    zero."""
    seconds = [0]
    for before, line in zip(run, run[1:]):
        seconds.append(seconds[-1] + (line.seconds - before.seconds if line.file == before.file else 0))
    return seconds


def summed(run: list[Line]) -> float:
    """Returns the charge that left the battery over the whole run, in mAh, as
    the sum of the gauge's currents."""
    total = 0.0
    for before, line in zip(run, run[1:]):
        if line.file == before.file:
            total -= line.milliamps * (line.seconds - before.seconds) / 3600
    return total


def voltage_at(run: list[Line], at: int) -> int:
    """Returns the median voltage of the settled lines around line `at`, which
    must be settled. Ignores lines beyond an unsettled line."""
    first, end = at, at + 1
    while first > 0 and first > at - LINES_AROUND and run[first - 1].settled:
        first -= 1
    while end < len(run) and end < at + LINES_AROUND and run[end].settled:
        end += 1
    begin = max(first, min(at - LINES_AROUND // 2, end - LINES_AROUND))
    return round(statistics.median(line.millivolts for line in run[begin : min(begin + LINES_AROUND, end)]))


def charge_out(run: list[Line], stop: int, capacity: int | None) -> list[float]:
    """Returns the charge that had left the battery at each line, in mAh: by the
    gauge's count, or in proportion to the time if `capacity` is given."""
    if run[-1].millivolts >= stop:
        raise Unusable(f"the run ends at {run[-1].millivolts} mV, and the check switches off under {stop} mV")
    if capacity is not None:
        seconds = elapsed(run)
        if seconds[-1] <= 0:
            raise Unusable("the record's times do not advance")
        return [capacity * at / seconds[-1] for at in seconds]
    out = counted_out(run)
    if out[-1] <= 0:
        raise Unusable("the gauge counted no charge out of the battery")
    currents = summed(run)
    if abs(currents - out[-1]) > MOST_APART * out[-1]:
        raise Unusable(f"the gauge counted {out[-1]} mAh, and its currents come to {currents:.0f} mAh")
    return [float(mah) for mah in out]


def voltages_at_tenths(run: list[Line], out: list[float]) -> list[int]:
    """Returns the voltages at 0%, 10%, and so on to 100%."""
    settled = [index for index, line in enumerate(run) if line.settled]
    if not settled:
        raise Unusable("the processor was never idle for long enough to read a voltage")
    voltages = []
    for tenth in range(11):
        wanted = out[-1] * (10 - tenth) / 10
        # Interpolates between the nearest settled lines on both sides.
        before = max((index for index in settled if out[index] <= wanted), default=settled[0])
        after = min((index for index in settled if out[index] >= wanted), default=settled[-1])
        share = (wanted - out[before]) / (out[after] - out[before]) if out[after] > out[before] else 0
        high, low = voltage_at(run, before), voltage_at(run, after)
        voltages.append(round(high + (low - high) * min(max(share, 0), 1)))
    for tenth in range(10):
        if voltages[tenth] >= voltages[tenth + 1]:
            raise Unusable(
                f"the voltage does not fall with the charge: {voltages[tenth]} mV with {tenth * 10}% left, "
                f"{voltages[tenth + 1]} mV with {tenth * 10 + 10}%"
            )
    return voltages


def worst_level(run: list[Line], out: list[float]) -> tuple[int, int, int] | None:
    """Finds the largest difference between the firmware's level and the charge
    left. Returns the difference, the level, and the percentage left, or None if
    the record has no level that the script can compare."""
    busy = any(not line.settled for line in run)
    apart = []
    for line, used in zip(run, out):
        if line.level is not None and line.settled and not (busy and line.from_voltage):
            left = round(100 * (1 - used / out[-1]))
            apart.append((abs(line.level - left), line.level, left))
    return max(apart, default=None, key=lambda at: at[0])


def main() -> int:
    parser = argparse.ArgumentParser(description="Works out a battery's model from a power check's record.")
    parser.add_argument("records", nargs="+", type=Path, metavar="RECORD")
    parser.add_argument("--from-start", action="store_true", help="the record's first line on the battery is full")
    parser.add_argument("--capacity", type=int, metavar="MAH",
                        help="the battery's capacity, for a device whose gauge counts no charge")
    options = parser.parse_args()
    if options.capacity is not None and not 0 < options.capacity < COUNTS:
        parser.error("--capacity takes a number of mAh from 1 to 65535")
    try:
        run, stop = discharge(options.records, options.from_start, options.capacity is None)
        out = charge_out(run, stop, options.capacity)
        voltages = voltages_at_tenths(run, out)
    except (OSError, Unusable) as error:
        print(f"battery-model: {error}", file=sys.stderr)
        return 1
    capacity = round(out[-1])
    if options.capacity is None:
        mean = statistics.fmean(line.milliamps for line in run)
        print(f"The battery gave {capacity} mAh over {len(run)} lines, at {-mean:.0f} mA on average,")
    else:
        hours = elapsed(run)[-1] / 3600
        print(f"The battery lasted {hours:.1f} hours, which is {capacity / hours:.0f} mA if it gave {capacity} mAh,")
    print(f"from {run[0].millivolts} mV to {run[-1].millivolts} mV.")
    if worst := worst_level(run, out):
        print(f"The firmware's level was at most {worst[0]} percent away: it read {worst[1]}% with {worst[2]}% left.")
    print()
    print("    .capacityMah = " + str(round(capacity, -1)) + ",")
    print("    .millivoltsAtTenths = {" + ", ".join(str(voltage) for voltage in voltages) + "},")
    return 0


if __name__ == "__main__":
    sys.exit(main())
