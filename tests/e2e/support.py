"""Helpers with which the end-to-end tests report faults, and run a tool or the
desktop application.

A script must set sys.dont_write_bytecode before it imports this module.
Otherwise Python writes a compiled copy of the module beside it.
"""

from __future__ import annotations

import os
import re
import subprocess
import time
from pathlib import Path

LOG_LINE = re.compile(r"\[\s*[\d.]+\] log  (.*)$")


class Failure(Exception):
    """A fault that a test found. The message describes it."""


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


def run(*command: object, **options) -> subprocess.CompletedProcess:
    """Runs a program until it exits, and returns its exit code and the bytes
    that it printed.

    `options` are those of subprocess.run. Unless they include an environment,
    the program inherits no BN_* variables.

    An argument may be a path or a number. An argument of bytes reaches the
    program unchanged, because the name of a file in a book may not be UTF-8.
    """
    if options.get("env") is None:
        options["env"] = environment_with({})
    return subprocess.run([part if isinstance(part, (str, bytes)) else str(part) for part in command],
                          capture_output=True, check=False, **options)


def environment_with(settings: dict[str, object]) -> dict[str, str]:
    """Returns this process's environment, with `settings` as its only BN_*
    variables.

    The desktop application and the tools read their settings from BN_*
    variables. A variable that the person who runs the tests has set must not
    change a test.
    """
    others = {name: value for name, value in os.environ.items() if not name.startswith("BN_")}
    return others | {name: str(value) for name, value in settings.items()}


def run_application(app: str | Path, milliseconds: int, **settings: object) -> subprocess.CompletedProcess:
    """Runs the desktop application for `milliseconds`, with `settings` in its
    environment (environment_with).

    Deletes the file that BN_SERIAL_OUT names first. After the run, the file
    holds that run's capture or does not exist.
    """
    if "BN_SERIAL_OUT" in settings:
        Path(str(settings["BN_SERIAL_OUT"])).unlink(missing_ok=True)
    return run(app, "--run-ms", milliseconds, env=environment_with(settings))


def log_lines(trace_tool: str | Path, capture: Path, start: str = "") -> list[str]:
    """Returns the log lines in a capture that begin with `start`, as bn-trace
    prints them but without their times.
    """
    result = run(trace_tool, capture)
    expect(result.returncode == 0, f"bn-trace exited with {result.returncode} and printed {result.stderr!r}")
    matches = (LOG_LINE.match(line) for line in result.stdout.decode("utf-8", "replace").splitlines())
    return [match.group(1) for match in matches if match and match.group(1).startswith(start)]


def without_battery(lines: list[str]) -> list[str]:
    """Returns `lines` without those that report the battery's level. The
    application logs them in every run, among the lines of a check or a viewer.
    """
    return [line for line in lines if not line.startswith("battery: ")]


def run_check(app: str | Path, trace_tool: str | Path, capture: Path, last: str, seconds: int = 600,
              **settings: object) -> list[str]:
    """Runs a device check in the desktop application, and returns the lines
    that the check logged.

    `settings` turn the check on, as in run_application. `last` is the beginning
    of the last line that the check logs. The function stops the application
    once the capture contains that text, and fails if the check does not log it
    within `seconds`.
    """
    capture.unlink(missing_ok=True)
    application = subprocess.Popen([str(app), "--run-ms", str(seconds * 1000)],
                                   env=environment_with({**settings, "BN_SERIAL_OUT": capture}),
                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    began = time.monotonic()
    finished = False
    try:
        while application.poll() is None and time.monotonic() - began < seconds + 30:
            if capture.exists() and last.encode() in capture.read_bytes():
                finished = True
                break
            time.sleep(0.1)
    finally:
        if application.poll() is None:
            application.terminate()
        errors = application.communicate()[1]
    expect(finished, f"the check had not logged its last line, {last!r}, after {time.monotonic() - began:.0f} s; the "
           f"application exited with {application.returncode} and printed {errors[-400:]!r}")
    return without_battery(log_lines(trace_tool, capture))
