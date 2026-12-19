#!/usr/bin/env python3
"""End-to-end check of tools/stop-conflicting-runs.py, run by CTest.

tools/stop-conflicting-runs.py cancels the unfinished runs of each open pull
request that conflicts with main. This test gives it a made-up repository
in place of GitHub, and checks what the script promises:

  - it cancels every unfinished run of a pull request that conflicts, and
    no run that has finished;
  - it cancels no run of a pull request that merges cleanly;
  - it asks again about a pull request that GitHub has not answered, and
    about one whose test merge is with an older main, until GitHub answers
    for main's newest commit;
  - it leaves alone a pull request that GitHub has not answered in all its
    rounds, and waits only between rounds that it needs;
  - it reports a run that finished before GitHub could cancel it;
  - with --dry-run, it cancels nothing;
  - without a token, it refuses to run.

  stop_conflicting_runs.py TOOLS_FOLDER
"""

from __future__ import annotations

import importlib.util
import os
import subprocess
import sys
from pathlib import Path

MAIN = "main-new"
OLD = "main-old"


class Made:
    """A repository whose pull requests answer from lists: each question
    takes the next answer, and the last answer repeats."""

    def __init__(self, module, pulls: dict[int, list[tuple]], runs: dict[str, list], finished_late: set[int]) -> None:
        self.module = module
        self.pulls = pulls
        self.listed_runs = runs
        self.finished_late = finished_late
        self.asked: dict[int, int] = {}
        self.cancelled: list[int] = []

    def newest(self) -> str:
        return MAIN

    def open_pulls(self) -> list[int]:
        return list(self.pulls)

    def pull(self, number: int):
        answers = self.pulls[number]
        index = min(self.asked.get(number, 0), len(answers) - 1)
        self.asked[number] = self.asked.get(number, 0) + 1
        state, mergeable, base = answers[index]
        merge = f"merge-{number}-{base}" if base else None
        return self.module.Pull(number, state, f"head-{number}", mergeable, merge)

    def parents(self, commit: str) -> list[str]:
        _, number, base = commit.split("-", 2)
        return [base, f"head-{number}"]

    def runs(self, head: str) -> list:
        return self.listed_runs.get(head, [])

    def cancel(self, run: int) -> bool:
        if run in self.finished_late:
            return False
        self.cancelled.append(run)
        return True


def main() -> int:
    tool = Path(sys.argv[1]) / "stop-conflicting-runs.py"
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("stop_conflicting_runs", tool)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    Run = module.Run
    failures = []

    def check(condition: bool, what: str) -> None:
        if not condition:
            failures.append(what)

    def made() -> Made:
        open_, conflicts, merges = "open", False, True
        return Made(module, {
            # Conflicts at the first question.
            1: [(open_, conflicts, None)],
            # Merges cleanly with main's newest commit.
            2: [(open_, merges, MAIN)],
            # Unanswered twice, then conflicts.
            3: [(open_, None, None), (open_, None, None), (open_, conflicts, None)],
            # Answered for the older main first, then for the newest.
            4: [(open_, merges, OLD), (open_, merges, MAIN)],
            # Never answered.
            5: [(open_, None, None)],
            # Conflicts, and one of its runs finishes before the cancel.
            6: [(open_, conflicts, None)],
            # Closed while the script ran.
            7: [(open_, None, None), ("closed", None, None)],
            # Conflicts, with nothing left running.
            8: [(open_, conflicts, None)],
        }, {
            "head-1": [Run(11, "CI", False), Run(12, "Fuzz", False), Run(13, "CI", True)],
            "head-2": [Run(21, "CI", False)],
            "head-3": [Run(31, "CI", False)],
            "head-4": [Run(41, "CI", False)],
            "head-5": [Run(51, "CI", False)],
            "head-6": [Run(61, "CI", False), Run(62, "Fuzz", False)],
            "head-8": [Run(81, "CI", True)],
        }, {62})

    waits: list[float] = []
    repository = made()
    lines = list(module.stop(repository, dry_run=False, rounds=4, wait=1.5, sleep=waits.append))
    said = "\n".join(lines)
    check(sorted(repository.cancelled) == [11, 12, 31, 61], f"cancelled {sorted(repository.cancelled)}, not [11, 12, 31, 61]")
    check(repository.asked == {1: 1, 2: 1, 3: 3, 4: 2, 5: 4, 6: 1, 7: 2, 8: 1},
          f"asked about the pull requests {repository.asked} times")
    check(waits == [1.5, 1.5, 1.5], f"waited {waits}, not three times between four rounds")
    expected = [
        "#1: conflicts with main; cancelled CI 11; cancelled Fuzz 12.",
        "#2: merges cleanly with main at main-new.",
        "#3: conflicts with main; cancelled CI 31.",
        "#4: merges cleanly with main at main-new.",
        "#6: conflicts with main; cancelled CI 61; Fuzz 62 had finished.",
        "#7: was closed while the script ran.",
        "#8: conflicts with main, and has no unfinished run.",
        "#5: GitHub had not said whether it conflicts after 4 questions; left alone.",
    ]
    check(lines == expected, "printed:\n" + said)

    waits = []
    repository = made()
    lines = list(module.stop(repository, dry_run=True, rounds=4, wait=1.5, sleep=waits.append))
    check(repository.cancelled == [], f"a dry run cancelled {repository.cancelled}")
    check("#1: conflicts with main; would cancel CI 11; would cancel Fuzz 12." in lines,
          "a dry run did not say what it would cancel:\n" + "\n".join(lines))

    waits = []
    repository = Made(module, {1: [("open", False, None)], 2: [("open", True, MAIN)]}, {"head-1": [Run(11, "CI", False)]}, set())
    lines = list(module.stop(repository, dry_run=False, rounds=4, wait=1.5, sleep=waits.append))
    check(waits == [] and repository.cancelled == [11], f"with every answer at once, it waited {waits} and cancelled {repository.cancelled}")

    repository = Made(module, {}, {}, set())
    lines = list(module.stop(repository, dry_run=False, sleep=waits.append))
    check(lines == ["No pull request into main is open."], f"with no pull request open, it printed {lines}")

    environment = {key: value for key, value in os.environ.items() if key not in ("GITHUB_TOKEN", "GH_TOKEN")}
    ran = subprocess.run([sys.executable, str(tool), "--repository", "someone/something"], capture_output=True, text=True,
                         check=False, env=environment)
    check(ran.returncode == 2 and "GITHUB_TOKEN" in ran.stderr, f"without a token: {ran.returncode} {ran.stderr}")
    ran = subprocess.run([sys.executable, str(tool), "--nothing"], capture_output=True, text=True, check=False)
    check(ran.returncode == 2, f"an unknown argument was not refused: {ran.returncode} {ran.stderr}")

    for failure in failures:
        print(f"FAIL: {failure}")
    if failures:
        return 1
    print("stop-conflicting-runs: every case passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
