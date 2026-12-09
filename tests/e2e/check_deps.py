#!/usr/bin/env python3
"""End-to-end check of tools/check-deps.py, run by CTest.

tools/check-deps.py reports which pinned dependencies have a newer release
than the pinned one. This test passes it each project's newest version, so
that it sends no requests to GitHub, and checks what the tool promises:

  - it reads every dependency's pin from the file that holds it;
  - with nothing newer than the pins, it passes;
  - with one newer release, it fails, and names that dependency and where
    it is pinned;
  - it compares versions as numbers: 2.10 is after 2.9, and 1.4 is 1.4.0;
  - it refuses a name that it does not know.

  check_deps.py TOOLS_FOLDER
"""

from __future__ import annotations

import importlib.util
import subprocess
import sys
from pathlib import Path


def run(tool: Path, *arguments: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, str(tool), *arguments], capture_output=True, text=True, check=False)


def main() -> int:
    tools = Path(sys.argv[1])
    tool = tools / "check-deps.py"
    spec = importlib.util.spec_from_file_location("check_deps", tool)
    module = importlib.util.module_from_spec(spec)
    sys.dont_write_bytecode = True
    spec.loader.exec_module(module)
    names = [d.name for d in module.DEPENDENCIES]
    failures = []

    for dependency in module.DEPENDENCIES:
        try:
            module.pinned(dependency)
        except RuntimeError as error:
            failures.append(f"the pin of {dependency.name} was not read: {error}")

    old = [arg for name in names for arg in ("--newest", f"{name}=0.1")]
    checked = run(tool, *old)
    if checked.returncode != 0 or checked.stdout.count("up to date") != len(names):
        failures.append(f"nothing newer did not pass: {checked.returncode} {checked.stdout}{checked.stderr}")

    newer = [arg for name in names for arg in ("--newest", f"{name}={'999.0' if name == 'expat' else '0.1'}")]
    checked = run(tool, *newer)
    if checked.returncode != 1 or "999.0 is available: update the pin in third_party/expat/CMakeLists.txt" not in checked.stdout or checked.stdout.count("is available") != 1:
        failures.append(f"one newer was not the one failed and named: {checked.returncode} {checked.stdout}{checked.stderr}")

    if not module.numbers("2.10.0") > module.numbers("2.9.9"):
        failures.append("2.10.0 was not after 2.9.9")
    if module.numbers("1.4") != module.numbers("1.4.0"):
        failures.append("1.4 was not 1.4.0")

    checked = run(tool, "--newest", "nothing=1.0")
    if checked.returncode != 2:
        failures.append(f"a name it does not know was not refused: {checked.returncode} {checked.stdout}{checked.stderr}")

    for failure in failures:
        print(f"FAIL: {failure}")
    if failures:
        return 1
    print("check-deps: every case as promised")
    return 0


if __name__ == "__main__":
    sys.exit(main())
