#!/usr/bin/env python3
"""End-to-end check of what tools/fuzz.py decides before it fuzzes, run by CTest.

tools/fuzz.py builds the fuzz targets and runs them, and tells the fuzz
workflow (.github/workflows/fuzz.yml) which targets each of its jobs
fuzzes. This test builds and fuzzes nothing: it gives the script stand-ins
for cmake and clang, and checks what the script promises:

  - --groups divides the whole list of targets, in its order, into groups
    of four, numbered from 1, and names every target once;
  - for named targets it prints only the groups that hold one of them,
    each with the number it has in the whole list and with only the named
    targets, so the workflow keeps a group's inputs under the same number
    whichever targets a run names;
  - it refuses a target that the list does not have;
  - the workflow's own plan step prints those jobs, and the seconds that
    the event calls for, and its fuzz job keeps a group's inputs under the
    group's number;
  - inside a turn of tools/queued that has a number of processors, the
    script builds with that many, and with no turn it leaves the number to
    the build.

  fuzz_tool.py TOOLS_FOLDER WORK_DIR
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import textwrap
from pathlib import Path

failures = 0


def check(condition: bool, what: str) -> None:
    global failures
    if not condition:
        failures += 1
        print(f"FAILED: {what}")


def run(tool: Path, *arguments: str, **more) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, str(tool), *arguments], capture_output=True, text=True, check=False, **more)


def groups_of(tool: Path, *targets: str) -> list[dict]:
    done = run(tool, "--groups", *targets)
    check(done.returncode == 0, f"--groups {' '.join(targets)} exits with 0 ({done.stderr.strip()})")
    try:
        return json.loads(done.stdout)
    except ValueError:
        check(False, f"--groups {' '.join(targets)} prints JSON ({done.stdout!r})")
        return []


def the_groups(tool: Path) -> None:
    targets = run(tool, "--list").stdout.split()
    check(len(targets) > 8, f"--list names the targets ({len(targets)})")
    whole = groups_of(tool)
    check([job["number"] for job in whole] == list(range(1, len(whole) + 1)), "the groups of the whole list are numbered from 1")
    check(" ".join(job["targets"] for job in whole).split() == targets, "the groups name every target once, in the list's order")
    check(all(len(job["targets"].split()) == 4 for job in whole[:-1]) and 1 <= len(whole[-1]["targets"].split()) <= 4,
          f"each group but the last has four targets ({[job['targets'] for job in whole]})")
    number_of = {target: job["number"] for job in whole for target in job["targets"].split()}

    # Two targets of the last full group, named in the other order, and one of the first group.
    late = whole[-2]["targets"].split()
    first = whole[0]["targets"].split()[1]
    some = groups_of(tool, late[2], late[0], first)
    check(some == [{"number": 1, "targets": first}, {"number": whole[-2]["number"], "targets": f"{late[0]} {late[2]}"}],
          f"named targets come in their own groups, with those groups' numbers and in the list's order ({some})")
    check(all(number_of[target] == job["number"] for job in some for target in job["targets"].split()),
          "a named target has the number of its group in the whole list")
    one = groups_of(tool, targets[-1])
    check(one == [{"number": whole[-1]["number"], "targets": targets[-1]}], f"one named target is one job, with its group's number ({one})")

    unknown = run(tool, "--groups", "no_such_target")
    check(unknown.returncode != 0 and unknown.stdout == "" and "no_such_target" in unknown.stderr,
          f"--groups refuses a target that the list does not have ({unknown.returncode}, {unknown.stdout!r})")


def the_workflow(tool: Path) -> None:
    workflow = (tool.parent.parent / ".github" / "workflows" / "fuzz.yml").read_text(encoding="utf-8")
    begin, end = workflow.find("<<'PLAN'\n"), workflow.find("\n          PLAN\n")
    check(0 < begin < end, "the workflow's plan step holds a script between <<'PLAN' and PLAN")
    if not 0 < begin < end:
        return
    plan = textwrap.dedent(workflow[begin + len("<<'PLAN'\n") : end])
    whole = groups_of(tool)
    late = whole[-2]["targets"].split()

    def planned(event: str, seconds: str, targets: str) -> tuple[int, dict[str, str]]:
        environment = {**os.environ, "EVENT": event, "ASKED_SECONDS": seconds, "ASKED_TARGETS": targets}
        done = subprocess.run([sys.executable, "-c", plan], capture_output=True, text=True, check=False, cwd=tool.parent.parent, env=environment)
        return done.returncode, dict(line.split("=", 1) for line in done.stdout.splitlines() if "=" in line)

    code, said = planned("schedule", "", "")
    check(code == 0 and said.get("seconds") == "1800" and json.loads(said.get("jobs", "[]")) == whole,
          f"the nightly run fuzzes every group for half an hour ({code}, {said.get('seconds')})")
    code, said = planned("pull_request", "", "")
    check(code == 0 and said.get("seconds") == "300" and json.loads(said.get("jobs", "[]")) == whole,
          f"a pull request's run fuzzes every group for five minutes ({code}, {said.get('seconds')})")
    code, said = planned("workflow_dispatch", "120", f"{late[1]} {late[0]}")
    check(code == 0 and said.get("seconds") == "120" and json.loads(said.get("jobs", "[]")) == groups_of(tool, late[0], late[1]),
          f"a run started by hand fuzzes the named targets in their own group, for the seconds asked ({code}, {said})")
    check(json.loads(said.get("jobs", "[]")) == [{"number": whole[-2]["number"], "targets": f"{late[0]} {late[1]}"}],
          f"that group has the number it has in the whole list ({said.get('jobs')})")
    code, said = planned("workflow_dispatch", "120", "no_such_target")
    check(code != 0 and "jobs" not in said, f"the plan fails for a target that the list does not have ({code}, {said})")
    code, said = planned("workflow_dispatch", "soon", "")
    check(code != 0, f"the plan fails for seconds that are not a number ({code})")

    # The key it brings them back under, the beginning of a key that it accepts instead, and the key it keeps them under.
    keys = [line.split(": ", 1)[1].strip() for line in workflow.splitlines() if ": fuzz-kept-" in line]
    check(len(keys) == 3 and all(key.startswith("fuzz-kept-${{ matrix.number }}-") for key in keys),
          f"the fuzz job brings back and keeps a group's inputs under the group's number ({keys})")


def the_build(tool: Path, work: Path) -> None:
    if work.exists():
        shutil.rmtree(work)
    stand_ins = work / "bin"
    stand_ins.mkdir(parents=True)
    ran = work / "cmake-ran"
    major = (tool.parent / "llvm-version").read_text().strip()
    cmake = stand_ins / "cmake"
    cmake.write_text(f'#!/bin/sh\necho "$*" >> "{ran}"\n')
    clang = stand_ins / "clang"
    clang.write_text(f'#!/bin/sh\necho "clang version {major}.1.0"\n')
    for stand_in in (cmake, clang):
        stand_in.chmod(0o755)

    def built(cores: str | None) -> list[str]:
        ran.write_text("")
        # The script holds a turn already, so it asks the queue for none.
        environment = {**os.environ, "PATH": f"{stand_ins}{os.pathsep}{os.environ['PATH']}", "CLANG": str(clang), "BN_QUEUE_HELD": "heavy"}
        environment.pop("BN_QUEUE_TURN_CORES", None)
        environment.pop("BN_QUEUE_OFF", None)
        if cores is not None:
            environment["BN_QUEUE_TURN_CORES"] = cores
        done = run(tool, "--only-build", env=environment)
        check(done.returncode == 0, f"--only-build exits with 0 with stand-ins for cmake and clang ({done.stderr.strip()})")
        return [line for line in ran.read_text().splitlines() if line.startswith("--build ")]

    check(built("3") == ["--build --preset fuzz --parallel 3", "--build --preset fuzz-noasan --parallel 3"],
          f"in a turn with three processors, each build uses three ({built('3')})")
    check(built(None) == ["--build --preset fuzz", "--build --preset fuzz-noasan"],
          f"with no turn, the script leaves the number of processors to the build ({built(None)})")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = Path(sys.argv[1]).resolve() / "fuzz.py"
    work = Path(sys.argv[2]).resolve()
    for test in (lambda: the_groups(tool), lambda: the_workflow(tool), lambda: the_build(tool, work)):
        test()
    if failures == 0:
        print("ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
