"""Tests tools/clock-check.py with a simulated device, without pyserial."""

import contextlib
import io
import runpy
import unittest
from datetime import datetime, timedelta
from pathlib import Path

tool = runpy.run_path(str(Path(__file__).resolve().parents[2] / "tools/clock-check.py"))
ClockError = tool["ClockError"]


class Computer:
    """Simulates this computer's time, and replaces the tool's time module.

    The time advances only when the tool sleeps or uses the port, so the results
    do not depend on the speed of the machine that runs the test.
    """

    BEGAN = datetime(2026, 12, 30, 21, 15, 8, 640000)

    def __init__(self):
        self.now = self.BEGAN

    def monotonic(self):
        return (self.now - self.BEGAN).total_seconds()

    def sleep(self, seconds):
        if seconds < 0:
            raise ValueError("sleep length must be non-negative")
        self.now += timedelta(seconds=seconds)


computer = Computer()


class ComputerDatetime(datetime):
    """A datetime class that returns the simulated time as the current time."""

    @classmethod
    def now(cls):
        return computer.now


tool["Device"].ahead.__globals__.update(time=computer, datetime=ComputerDatetime)


class Port:
    """A serial port that answers as the clock check's firmware does."""

    # The duration of one call to read_until or write.
    CALL_SECONDS = 0.001

    def __init__(self, ahead: float | None = 0.0, *, ready="ready", stopped=False, accepts="ok"):
        self.ahead = ahead  # The clock's lead over this computer, in seconds, or None if the clock is not set.
        self.ready = ready
        self.stopped = stopped
        self.accepts = accepts
        self.dtr = True
        self._rts = False
        self.requests = []
        self.out = bytearray(b"left over\n")
        self.frozen = computer.now

    @property
    def rts(self):
        return self._rts

    @rts.setter
    def rts(self, level):
        if self._rts and not level:
            self.out += b"boot noise\r\nBN-CLO"
            self.out += b"\nBN-CLOCK " + self.ready.encode() + b"\r\n"
        self._rts = level

    def reset_input_buffer(self):
        self.out.clear()

    def read_until(self, end, size):
        computer.sleep(self.CALL_SECONDS)
        # Returns only a few bytes in each call, so that an answer arrives in
        # pieces.
        count = min(7, size, len(self.out))
        found = self.out.find(end, 0, count)
        count = found + 1 if found >= 0 else count
        piece = bytes(self.out[:count])
        del self.out[:count]
        return piece

    def write(self, request):
        computer.sleep(self.CALL_SECONDS)
        text = request.decode()
        assert text.endswith("\n")
        self.requests.append(text.rstrip("\n"))
        if text == "READ\n":
            if self.ahead is None:
                self.say("time not set")
            else:
                now = self.frozen if self.stopped else computer.now
                self.say("time " + (now + timedelta(seconds=self.ahead)).strftime("%Y-%m-%d %H:%M:%S"))
        elif text.startswith("SET "):
            if self.accepts == "ok":
                self.ahead = (datetime.strptime(text[4:].strip(), "%Y-%m-%d %H:%M:%S") - computer.now).total_seconds()
            self.say("set " + self.accepts)
        elif text == "END\n":
            self.say("done")
        return len(request)

    def say(self, text):
        self.out += b"BN-CLOCK " + text.encode() + b"\r\n"


def run(port, setting=False):
    shown = io.StringIO()
    with contextlib.redirect_stdout(shown):
        code = tool["check"](port, setting)
    return code, shown.getvalue()


class ClockCheck(unittest.TestCase):
    def setUp(self):
        computer.now = Computer.BEGAN

    def test_reads_how_far_ahead_the_clock_is(self):
        port = Port(ahead=3.4)
        device = tool["Device"](port)
        device.restart()
        _, ahead = device.ahead()
        self.assertAlmostEqual(ahead, 3.4, delta=0.005)
        self.assertNotIn("END", port.requests)

    def test_reports_the_time_and_lets_the_device_go_on(self):
        port = Port(ahead=-7300)
        code, shown = run(port)
        self.assertEqual(code, 0)
        self.assertIn("2.0 hours behind this computer's", shown)
        self.assertEqual(port.requests[-1], "END")
        self.assertFalse([request for request in port.requests if request.startswith("SET")])

    def test_sets_the_clock_to_this_computers_time(self):
        port = Port(ahead=None)
        code, shown = run(port, setting=True)
        self.assertEqual(code, 0, shown)
        self.assertIn("the same as this computer's", shown)
        self.assertAlmostEqual(port.ahead, 0, delta=0.005)
        self.assertEqual(len([request for request in port.requests if request.startswith("SET")]), 1)

    def test_reports_a_clock_that_is_not_set(self):
        port = Port(ahead=None)
        code, shown = run(port)
        self.assertEqual((code, shown), (1, "The clock is not set.\n"))
        self.assertEqual(port.requests, ["READ", "END"])

    def test_fails_when_the_clock_does_not_run(self):
        port = Port(stopped=True)
        with self.assertRaisesRegex(ClockError, "does not run"):
            run(port)

    def test_fails_when_the_clock_rejects_the_time(self):
        with self.assertRaisesRegex(ClockError, "could not be set: no answer"):
            run(Port(accepts="no answer"), setting=True)

    def test_fails_when_the_device_has_no_clock(self):
        with self.assertRaisesRegex(ClockError, "no clock that it knows"):
            run(Port(ready="none"))

    def test_describes_a_difference_in_a_unit_that_suits_it(self):
        describe = tool["describe"]
        self.assertEqual(describe(0.01), "the same as this computer's")
        self.assertEqual(describe(-0.52), "0.52 s behind this computer's")
        self.assertEqual(describe(7200), "2.0 hours ahead of this computer's")
        self.assertEqual(describe(-59270400), "686.0 days behind this computer's")


if __name__ == "__main__":
    unittest.main()
