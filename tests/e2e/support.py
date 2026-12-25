"""What the end-to-end tests share: how a test reports what is wrong, and how it runs a tool or the desktop application.

A script that imports this module sets sys.dont_write_bytecode first, or
Python leaves a compiled copy of the module beside it.
"""

from __future__ import annotations

import os
import re
import subprocess
import time
from pathlib import Path

LOG_LINE = re.compile(r"\[\s*[\d.]+\] log  (.*)$")


class Failure(Exception):
    """Something that a test found wrong, which the message describes."""


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


def run(*command: object, **options) -> subprocess.CompletedProcess:
    """Runs a program until it exits, and returns its exit code and the bytes it printed. `options` are those of
    subprocess.run. Unless the caller supplies an environment, the program inherits no BN_* variables.

    An argument may be a path or a number. One of bytes, such as the name of
    a file in a book, which may not be UTF-8, reaches the program unchanged.
    """
    if options.get("env") is None:
        options["env"] = environment_with({})
    return subprocess.run([part if isinstance(part, (str, bytes)) else str(part) for part in command],
                          capture_output=True, check=False, **options)


def environment_with(settings: dict[str, object]) -> dict[str, str]:
    """This process's environment, in which the only variables with names that begin with BN_ are those in `settings`.

    The desktop application and the tools take their settings from such
    variables. So one that the person running the tests has set changes no
    test, and a run has no check or viewer that its test did not ask for.
    """
    others = {name: value for name, value in os.environ.items() if not name.startswith("BN_")}
    return others | {name: str(value) for name, value in settings.items()}


def run_application(app: str | Path, milliseconds: int, **settings: object) -> subprocess.CompletedProcess:
    """Runs the desktop application for `milliseconds`, with `settings` in its environment (environment_with).

    Deletes the file that BN_SERIAL_OUT names first, so that after the run the
    file holds that run's capture or does not exist.
    """
    if "BN_SERIAL_OUT" in settings:
        Path(str(settings["BN_SERIAL_OUT"])).unlink(missing_ok=True)
    return run(app, "--run-ms", milliseconds, env=environment_with(settings))


def log_lines(trace_tool: str | Path, capture: Path, start: str = "") -> list[str]:
    """The log lines in a capture that begin with `start`, as bn-trace prints them, without their times."""
    result = run(trace_tool, capture)
    expect(result.returncode == 0, f"bn-trace exited with {result.returncode} and printed {result.stderr!r}")
    matches = (LOG_LINE.match(line) for line in result.stdout.decode("utf-8", "replace").splitlines())
    return [match.group(1) for match in matches if match and match.group(1).startswith(start)]


def without_battery(lines: list[str]) -> list[str]:
    """The log lines but for those of the battery's level, which the application logs itself in every run, beside what
    a check or a viewer logs."""
    return [line for line in lines if not line.startswith("battery: ")]


def run_check(app: str | Path, trace_tool: str | Path, capture: Path, last: str, seconds: int = 600,
              **settings: object) -> list[str]:
    """Runs a device check in the desktop application, and returns the lines it logged.

    `settings` turn the check on, as run_application takes them, and `last`
    begins the last line that the check logs. The function looks for that line
    in what the application has sent so far, and stops the application once it
    is there. It fails if the check has not logged it within `seconds`.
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
