#!/usr/bin/env python3
"""End-to-end check of tools/fuzz.py around the fuzzing itself, run by CTest.

tools/fuzz.py builds the fuzz targets and runs them, and tells the fuzz
workflow (.github/workflows/fuzz.yml) which targets each of its jobs
fuzzes. This test builds and fuzzes nothing: it gives the script stand-ins
for cmake, clang and the targets, and checks what the script promises:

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
    the build;
  - the summary counts the inputs that a run replayed and the inputs that
    it tried after them, and a run that only replayed fails, with an exit
    code of its own unless another run found something;
  - --merge reduces the inputs kept for a target to those that either build
    needs, and leaves them all where the engine cannot merge them: because
    it fails, because an input makes the target fail, or because the merge
    takes longer than it may. It then stops everything that the merge
    started;
  - the workflow passes a pull request's run that only replayed, with a
    warning, and fails every other run that the script fails;
  - the workflow merges the inputs before it saves them, never for a pull
    request, and saves them under a key that no earlier attempt has taken.

  fuzz_tool.py TOOLS_FOLDER WORK_DIR
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import textwrap
import time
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
    check(keys[-1:] == ["fuzz-kept-${{ matrix.number }}-${{ github.run_id }}-${{ github.run_attempt }}"],
          f"each attempt of a run keeps the inputs under a key of its own ({keys[-1:]})")

    # The steps of the fuzz job, in order, each from its name to the next one's.
    steps = re.split(r"^      - name: ", workflow, flags=re.MULTILINE)[1:]
    merges = [number for number, step in enumerate(steps) if "tools/fuzz.py --merge" in step]
    saves = [number for number, step in enumerate(steps) if "actions/cache/save@" in step and "path: .fuzz/corpus" in step]
    check(len(merges) == 1 and len(saves) == 1 and merges[0] < saves[0], f"the fuzz job merges the inputs before it saves them ({merges}, {saves})")
    if len(merges) == 1 and len(saves) == 1:
        check("github.event_name != 'pull_request'" in steps[merges[0]] and "continue-on-error: true" in steps[merges[0]],
              "the job merges nothing for a pull request, and a merge that fails does not stop it from saving the inputs")
        check("if: always() && github.event_name != 'pull_request'" in steps[saves[0]], "the job saves the inputs whatever came before")


def the_fuzz_step(tool: Path, work: Path) -> None:
    """Runs the script of the workflow's step that fuzzes, in a folder with a stand-in for tools/fuzz.py."""
    workflow = (tool.parent.parent / ".github" / "workflows" / "fuzz.yml").read_text(encoding="utf-8")
    step = re.search(r"^      - name: Fuzz\n        run: \|\n((?:          .*\n)+)", workflow, flags=re.MULTILINE)
    check(step is not None, "the fuzz job has a step named Fuzz, which is a script")
    if step is None:
        return
    shutil.rmtree(work, ignore_errors=True)
    (work / "tools").mkdir(parents=True)
    stand_in = work / "tools" / "fuzz.py"
    stand_in.write_text('#!/bin/sh\necho "$@"\nexit "$EXIT"\n')
    stand_in.chmod(0o755)

    def fuzzed(event: str, code: int) -> tuple[int, bool]:
        environment = {**os.environ, "GITHUB_EVENT_NAME": event, "EXIT": str(code), "SECONDS_EACH": "300", "TARGETS": "svg png"}
        # GitHub runs a step's script with these options.
        done = subprocess.run(["bash", "-e", "-c", textwrap.dedent(step[1])], capture_output=True, text=True, check=False, cwd=work, env=environment)
        said = (work / "fuzz.txt").read_text()
        check(said.endswith("--time 300 svg png\n"), f"the step fuzzes the job's targets for its seconds, and keeps what the script prints ({said!r}, {done.stderr!r})")
        return done.returncode, "::warning::" in done.stdout

    for event, codes in (("pull_request", ((0, 0, False), (1, 1, False), (3, 0, True))), ("schedule", ((0, 0, False), (1, 1, False), (3, 3, False)))):
        for exits, expected, warns in codes:
            result = fuzzed(event, exits)
            check(result == (expected, warns), f"in a run for {event}, where the script exits with {exits}, the step exits with {expected} and "
                  f"{'gives a' if warns else 'gives no'} warning ({result})")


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


# A stand-in for a fuzz target with the engine in it. It reaches one piece of code for each first letter of an input, and
# only the build without AddressSanitizer tells an "s" from a "t". BEHAVIOR, which the test sets, says what goes wrong.
ENGINE = r"""#!{python}
import hashlib, os, pathlib, subprocess, sys, time
options = dict(argument[1:].split("=", 1) for argument in sys.argv[1:] if argument.startswith("-"))
folders = [pathlib.Path(argument) for argument in sys.argv[1:] if not argument.startswith("-")]
plain = "fuzz-noasan" in sys.argv[0]
behavior = os.environ.get("BEHAVIOR", "")
inputs = [path for folder in folders for path in sorted(folder.iterdir())]

def reached(path):
    letter = path.read_bytes()[:1]
    return b"s" if letter == b"t" and not plain else letter

if options.get("merge") == "1":
    if behavior == "fails" and not plain:
        print("ERROR: something went wrong")
        sys.exit(1)
    if behavior == "hangs":
        # The engine merges in a process of its own.
        subprocess.run([sys.executable, "-c", "import os, pathlib, sys, time; pathlib.Path(sys.argv[1]).write_text(str(os.getpid())); time.sleep(60)", os.environ["CHILD"]])
    known = {{reached(path) for path in folders[0].iterdir()}}
    for path in sorted(folders[1].iterdir(), key=lambda path: path.stat().st_size):
        if reached(path) not in known:
            known.add(reached(path))
            data = path.read_bytes()
            (folders[0] / hashlib.sha1(data).hexdigest()).write_bytes(data)
            if behavior == "stumbles":
                break
    print(f"MERGE-OUTER: successful in {{2 if behavior == 'stumbles' else 1}} attempt(s)")
    sys.exit(0)

replayed = len(inputs)
tried = 0 if behavior in ("only replays", "finds") and not plain else 1000
print("INFO: Seed: 1")
print(f"#{{replayed // 2}}\tpulse  cov: 1 ft: 1 corp: 1/1b lim: 4 exec/s: 0 rss: 30Mb")
print(f"#{{replayed}}\tINITED cov: 1 ft: 1 corp: 1/1b exec/s: 0 rss: 30Mb")
print(f"stat::number_of_executed_units: {{replayed + tried}}")
print("stat::new_units_added:          7")
if behavior == "finds" and plain:
    pathlib.Path(options["artifact_prefix"], "crash-1").write_bytes(b"x")
    sys.exit(77)
"""


def the_runs(tool: Path, work: Path) -> None:
    """Runs a copy of the script, in a repository that holds nothing but what the script reads, and stand-ins for its
    two builds of two targets."""
    if work.exists():
        shutil.rmtree(work)
    repository = work / "repository"
    (repository / "tools").mkdir(parents=True)
    for name in ("fuzz.py", "llvm-version"):
        shutil.copy(tool.parent / name, repository / "tools" / name)
    (repository / "tests" / "fuzz").mkdir(parents=True)
    (repository / "tests" / "fuzz" / "targets.txt").write_text("first 100 - bn_core\nsecond 100 - bn_core\n")
    for target in ("first", "second"):
        (repository / "tests" / "fuzz" / "inputs" / target).mkdir(parents=True)
        (repository / "tests" / "fuzz" / "inputs" / target / "seed").write_bytes(b"a seed")
        for build in ("fuzz", "fuzz-noasan"):
            program = repository / "build" / build / "tests" / "fuzz" / f"fuzz_{target}"
            program.parent.mkdir(parents=True, exist_ok=True)
            program.write_text(ENGINE.format(python=sys.executable))
            program.chmod(0o755)
    corpus = repository / ".fuzz" / "corpus" / "first"
    child = work / "child"

    def kept() -> dict[str, bytes]:
        return {path.name: path.read_bytes() for path in corpus.iterdir()}

    def keep(*inputs: bytes) -> dict[str, bytes]:
        shutil.rmtree(corpus, ignore_errors=True)
        corpus.mkdir(parents=True)
        for data in inputs:
            (corpus / hashlib.sha1(data).hexdigest()).write_bytes(data)
        return kept()

    def fuzz(behavior: str, *arguments: str) -> subprocess.CompletedProcess[str]:
        # The script holds a turn already, and has built the targets already.
        environment = {**os.environ, "BN_QUEUE_HELD": "background", "BEHAVIOR": behavior, "CHILD": str(child)}
        environment.pop("BN_QUEUE_TURN_CORES", None)
        return run(repository / "tools" / "fuzz.py", "--built", *arguments, env=environment)

    def row(printed: str, *begins: str) -> list[str]:
        """The fields of the line of the summary that begins with these."""
        return next((line.split() for line in printed.splitlines() if line.split()[: len(begins)] == list(begins)), [])

    keep(b"x", b"xx", b"y")
    done = fuzz("", "first")
    check(done.returncode == 0 and "Nothing found." in done.stdout, f"a run that tried inputs and found nothing passes ({done.returncode}, {done.stdout})")
    check(row(done.stdout, "first", "fuzz")[2:5] == ["4", "1,000", "7"],
          f"the summary counts apart the 4 inputs that the run replayed and the 1,000 that it tried ({done.stdout})")
    done = fuzz("only replays", "first")
    check(done.returncode == 3 and "Nothing found." not in done.stdout and "1 of 2 runs tried nothing new" in done.stdout,
          f"where a run only replayed the kept inputs, the script exits with 3, and does not say that it found nothing ({done.returncode}, {done.stdout})")
    check(row(done.stdout, "first", "fuzz")[2:7] == ["4", "0", "7", "NOTHING", "TRIED:"] and row(done.stdout, "first", "fuzz-noasan")[-2:] == ["nothing", "found"],
          f"the summary says which build's run only replayed ({done.stdout})")
    done = fuzz("finds", "first")
    check(done.returncode == 1 and "1 of 2 runs tried nothing new" in done.stdout and row(done.stdout, "first", "fuzz-noasan")[-2:] == ["FOUND", "1"],
          f"where one run only replayed and the other found something, the script exits with 1 ({done.returncode}, {done.stdout})")

    before = keep(b"x", b"xx", b"xyz", b"y", b"yy", b"s1", b"t12")
    done = fuzz("", "--merge", "first", "second")
    after = kept()
    check(done.returncode == 0 and sorted(after.values()) == [b"s1", b"t12", b"x", b"y"],
          f"--merge keeps the smallest input for each thing that either build reaches ({done.returncode}, {sorted(after.values())}, {done.stdout}{done.stderr})")
    check(all(before.get(name) == data for name, data in after.items()), "an input that stays keeps its name and its bytes")
    check(row(done.stdout, "first")[1:] == ["7", "4", "merged"] and row(done.stdout, "second")[1:] == ["0", "0", "nothing", "to", "merge"],
          f"--merge reports how many inputs each target had, and has ({done.stdout})")
    check(not (repository / ".fuzz" / "corpus" / "second").exists() and not any((repository / ".fuzz" / "merged").iterdir()), "--merge leaves nothing else behind")
    done = fuzz("", "--merge", "first")
    check(done.returncode == 0 and kept() == after, f"a second merge changes nothing ({sorted(kept().values())})")

    for behavior, seconds, says in (("fails", "60", "the merge itself failed in the fuzz build"),
                                    ("stumbles", "60", "an input makes the target fail in the fuzz-noasan build"),
                                    ("hangs", "3", "the merge did not end within 3 s")):
        before = keep(b"x", b"xx", b"y", b"yy")
        done = fuzz(behavior, "--merge", "--time", seconds, "first")
        check(done.returncode == 1 and kept() == before, f"where the merge {behavior}, all the inputs stay as they were ({done.returncode}, {sorted(kept().values())})")
        check(row(done.stdout, "first")[1:5] == ["4", "4", "NOT", "MERGED,"] and says in done.stdout, f"--merge says that {says} ({done.stdout})")

    def runs(process: str) -> bool:
        """Whether a process is running. One that has ended can stay listed, as a zombie, until its parent asks."""
        state = subprocess.run(["ps", "-o", "stat=", "-p", process], capture_output=True, text=True, check=False).stdout.strip()
        return state != "" and not state.startswith("Z")

    until = time.monotonic() + 10
    while runs(child.read_text()) and time.monotonic() < until:
        time.sleep(0.1)
    check(not runs(child.read_text()), "the script stops the process that a merge out of time had started")

    done = fuzz("", "--merge", "--shrink", "input", "first")
    check(done.returncode != 0 and "--merge" in done.stderr, f"the script refuses --merge together with --shrink ({done.returncode}, {done.stderr})")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = Path(sys.argv[1]).resolve() / "fuzz.py"
    work = Path(sys.argv[2]).resolve()
    for test in (lambda: the_groups(tool), lambda: the_workflow(tool), lambda: the_fuzz_step(tool, work / "step"),
                 lambda: the_build(tool, work / "build"), lambda: the_runs(tool, work / "runs")):
        test()
    if failures == 0:
        print("ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
