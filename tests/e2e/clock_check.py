"""Checks tools/clock-check.py against a simulated device, without pyserial."""

import contextlib
import io
import runpy
import time
import unittest
from datetime import datetime, timedelta
from pathlib import Path
from unittest.mock import patch

tool = runpy.run_path(str(Path(__file__).resolve().parents[2] / "tools/clock-check.py"))
ClockError = tool["ClockError"]


class SteadyTime(datetime):
    """This computer's time, without the jump that a correction of its clock during a test would cause."""

    BEGAN = datetime.now()
    BEGAN_MONOTONIC = time.monotonic()

    @classmethod
    def now(cls):
        return cls.BEGAN + timedelta(seconds=time.monotonic() - cls.BEGAN_MONOTONIC)


# The script and the simulated device must agree on the time.
tool["Device"].ahead.__globals__["datetime"] = SteadyTime


class Port:
    """A serial port with the clock check's firmware behind it."""

    def __init__(self, ahead: float | None = 0.0, *, ready="ready", stopped=False, accepts="ok"):
        self.ahead = ahead  # The clock's lead over this computer; None while it is not set.
        self.ready = ready
        self.stopped = stopped
        self.accepts = accepts
        self.dtr = True
        self._rts = False
        self.requests = []
        self.out = bytearray(b"left over\n")
        self.started = time.monotonic()
        self.frozen = SteadyTime.now()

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
        # At most a few bytes at a time, so that answers arrive in pieces.
        count = min(7, size, len(self.out))
        found = self.out.find(end, 0, count)
        count = found + 1 if found >= 0 else count
        piece = bytes(self.out[:count])
        del self.out[:count]
        return piece

    def write(self, request):
        text = request.decode()
        assert text.endswith("\n")
        self.requests.append(text.rstrip("\n"))
        if text == "READ\n":
            if self.ahead is None:
                self.say("time not set")
            else:
                now = self.frozen if self.stopped else SteadyTime.now()
                self.say("time " + (now + timedelta(seconds=self.ahead)).strftime("%Y-%m-%d %H:%M:%S"))
        elif text.startswith("SET "):
            if self.accepts == "ok":
                self.ahead = (datetime.strptime(text[4:].strip(), "%Y-%m-%d %H:%M:%S") - SteadyTime.now()).total_seconds()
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
    def test_reads_how_far_ahead_the_clock_is(self):
        port = Port(ahead=3.4)
        device = tool["Device"](port)
        device.restart()
        _, ahead = device.ahead()
        self.assertAlmostEqual(ahead, 3.4, delta=0.1)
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
        self.assertLess(abs(port.ahead), 0.1)
        self.assertEqual(len([request for request in port.requests if request.startswith("SET")]), 1)

    def test_reports_a_clock_that_is_not_set(self):
        port = Port(ahead=None)
        code, shown = run(port)
        self.assertEqual((code, shown), (1, "The clock is not set.\n"))
        self.assertEqual(port.requests, ["READ", "END"])

    def test_fails_when_the_clock_does_not_run(self):
        port = Port(stopped=True)
        with patch.dict(tool["Device"].ahead.__globals__, SECOND_SECONDS=0.2), \
                self.assertRaisesRegex(ClockError, "does not run"):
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
