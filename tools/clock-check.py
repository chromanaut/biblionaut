#!/usr/bin/env python3
"""Reads, and with --set first sets, the clock of a device over USB.

The device runs a firmware built with -DBN_CLOCK_CHECK=ON (docs/wall-clock.md).
The script restarts it, compares its clock with this computer's local time,
and lets it go on to its application. To find out whether a clock keeps the
time while the device is off, set it, switch the device off for as long as you
like, start it again and run the script without --set.
"""

from __future__ import annotations

import argparse
import sys
import time
from datetime import datetime, timedelta

PREFIX = b"BN-CLOCK "
FORM = "%Y-%m-%d %H:%M:%S"
# A clock that runs starts a new second within this time.
SECOND_SECONDS = 2.5


class ClockError(Exception):
    """The device did not do what the check needs."""


class Device:
    """The check's side of the conversation in app/firmware/main/clock_check.h."""

    def __init__(self, port):
        self.port = port

    def answer(self, seconds: float) -> str:
        """Returns the rest of the next line that begins with BN-CLOCK."""
        deadline = time.monotonic() + seconds
        pending = bytearray()
        while time.monotonic() < deadline:
            pending.extend(self.port.read_until(b"\n", size=512))
            if not pending.endswith(b"\n"):
                continue
            line = bytes(pending).rstrip(b"\r\n")
            pending.clear()
            if line.startswith(PREFIX):
                return line[len(PREFIX):].decode("ascii", errors="replace")
        raise ClockError("the device did not answer: does it run a firmware built with -DBN_CLOCK_CHECK=ON?")

    def restart(self) -> None:
        # Keep DTR low during the reset so the chip runs the application.
        self.port.dtr = False
        self.port.rts = True
        self.port.dtr = False
        time.sleep(0.2)
        self.port.reset_input_buffer()
        self.port.rts = False
        self.port.dtr = False
        ready = self.answer(15)
        if ready == "none":
            raise ClockError("the firmware found no clock that it knows on this device")
        if ready != "ready":
            raise ClockError(f"unexpected answer: {ready}")

    def request(self, text: str, expected: str) -> str:
        self.port.write(text.encode("ascii") + b"\n")
        answer = self.answer(3)
        if not answer.startswith(expected):
            raise ClockError(f"unexpected answer to {text}: {answer}")
        return answer[len(expected):]

    def read(self) -> datetime | None:
        """Returns the clock's time, or None if it is not set."""
        text = self.request("READ", "time ")
        if text == "not set":
            return None
        try:
            return datetime.strptime(text, FORM)
        except ValueError:
            raise ClockError(f"the clock gives no time: {text}") from None

    def set_to_now(self) -> None:
        # Set the clock at the start of one of the computer's seconds, so that
        # both clocks start their seconds together.
        now = datetime.now()
        begins = now.replace(microsecond=0) + timedelta(seconds=1)
        time.sleep((begins - now).total_seconds())
        status = self.request(f"SET {begins.strftime(FORM)}", "set ")
        if status != "ok":
            raise ClockError(f"the clock could not be set: {status}")

    def ahead(self) -> tuple[datetime, float] | None:
        """Waits for a new second of the clock. Returns its time and the number
        of seconds that it is ahead of this computer, or None if the clock is
        not set."""
        first = self.read()
        if first is None:
            return None
        deadline = time.monotonic() + SECOND_SECONDS
        before = datetime.now()
        while time.monotonic() < deadline:
            reading = self.read()
            after = datetime.now()
            if reading is None:
                return None
            if reading != first:
                # The second began between the two readings.
                began = before + (after - before) / 2
                return reading, (reading - began).total_seconds()
            before = after
        raise ClockError(f"the clock does not run: it still reads {first.strftime(FORM)}")


def describe(seconds: float) -> str:
    """Describes the difference between the two clocks in words."""
    if abs(seconds) < 0.05:
        return "the same as this computer's"
    size = abs(seconds)
    if size >= 172800:
        amount = f"{size / 86400:.1f} days"
    elif size >= 7200:
        amount = f"{size / 3600:.1f} hours"
    else:
        amount = f"{size:.2f} s"
    return f"{amount} {'ahead of' if seconds > 0 else 'behind'} this computer's"


def check(port, setting: bool) -> int:
    device = Device(port)
    device.restart()
    if setting:
        device.set_to_now()
    found = device.ahead()
    device.request("END", "done")
    if found is None:
        print("The clock is not set.")
        return 1
    reading, ahead = found
    print(f"The clock reads {reading.strftime(FORM)}, {describe(ahead)} ({ahead:+.2f} s).")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", help="the device's serial port")
    parser.add_argument("--set", action="store_true", dest="setting", help="first set the clock to this computer's time")
    args = parser.parse_args()
    try:
        import serial
    except ImportError:
        print("Install pyserial or use the ESP-IDF Python environment.", file=sys.stderr)
        return 2
    try:
        with serial.Serial(args.port, 115200, timeout=0.02, write_timeout=2) as port:
            return check(port, args.setting)
    except (OSError, ClockError) as error:
        print(f"Clock check: {error}.", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
