"""Runs clang-tidy for tools/check-header-includes.py and tools/check-firmware-tidy.py.

Each script passes this module a clang-tidy command for each file that the
script checks. This module waits for a turn among the machine's heavy checks
(docs/checks.md), finds a clang-tidy of the version that tools/llvm-version
names, and runs the commands.
"""

from __future__ import annotations

import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def find_clang_tidy(configured: str = "") -> str:
    """Returns the first clang-tidy of the version that tools/llvm-version names.

    Tries the one that CLANG_TIDY names, then `configured`, and then those that
    are installed. Exits if none of them has that version.
    """
    major = (ROOT / "tools" / "llvm-version").read_text().strip()
    candidates = [
        os.environ.get("CLANG_TIDY", ""),
        configured,
        f"clang-tidy-{major}",
        f"/opt/homebrew/opt/llvm@{major}/bin/clang-tidy",
        "/opt/homebrew/opt/llvm/bin/clang-tidy",
        f"/usr/local/opt/llvm@{major}/bin/clang-tidy",
        "clang-tidy",
    ]
    found = []
    for candidate in candidates:
        path = shutil.which(candidate) if candidate else None
        if path is None:
            continue
        version = subprocess.run([path, "--version"], capture_output=True, text=True, check=False).stdout
        match = re.search(r"version (\d+)\.", version)
        if match and match.group(1) == major:
            return path
        found.append(f"{candidate} ({match.group(1) if match else 'unknown version'})")
    detail = f" Found: {', '.join(found)}." if found else ""
    sys.exit(f"error: clang-tidy {major} is required (tools/llvm-version).{detail}")


def wait_for_turn(script: str) -> None:
    """Waits for a turn among the machine's heavy checks (docs/checks.md).

    Returns immediately if `script`, the script that is running, has its turn.
    Otherwise, does not return: tools/queued waits for a turn, and then starts
    the script again from the top with the same arguments.
    """
    if "heavy" not in os.environ.get("BN_QUEUE_HELD", "").split(":"):
        queued = str(ROOT / "tools" / "queued")
        os.execv(sys.executable, [sys.executable, queued, sys.executable, str(Path(script).resolve()), *sys.argv[1:]])


def examine(commands: list[list[str]], jobs: int) -> int:
    """Runs clang-tidy commands, `jobs` at a time, and prints their findings in the order of the commands.

    Returns the number of commands that failed or reported a finding.
    """

    def run(command: list[str]) -> tuple[int, str]:
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        # clang-tidy prints findings to standard output. Standard error has
        # only counts, unless clang-tidy could not read the file.
        output = result.stdout if result.stdout.strip() else (result.stderr if result.returncode != 0 else "")
        return result.returncode, output

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(jobs, 1)) as pool:
        for status, output in pool.map(run, commands):
            if status != 0 or output.strip():
                failed += 1
                print(output.replace(str(ROOT) + os.sep, "").rstrip())
    return failed
