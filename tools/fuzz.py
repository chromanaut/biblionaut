#!/usr/bin/env python3
"""Runs the fuzz targets with a fuzzing engine and reports what it found.

A fuzz target (tests/fuzz) passes whatever bytes it is given through one
reader of untrusted input, and ends the program if that reader goes wrong.
In an ordinary build the targets only run through the inputs kept in the
repository. This script builds them with LLVM's fuzzing engine, libFuzzer,
which generates new inputs, keeps each one that reaches code that no input
reached before, and continues from those for as long as it is allowed.

    tools/fuzz.py                  every target, a minute each
    tools/fuzz.py --time 3600      an hour each
    tools/fuzz.py xml zip          only those two
    tools/fuzz.py --merge          reduce the inputs kept for every target
    tools/fuzz.py --list           the names of the targets
    tools/fuzz.py --groups         the groups the workflow fuzzes them in

The script runs each target in two builds, side by side:

    fuzz          with AddressSanitizer and UndefinedBehaviorSanitizer
    fuzz-noasan   with UndefinedBehaviorSanitizer only

The second build exists because the heap inside a block
(core/region_heap.h), which the XML parser allocates from, is laid out one
way with AddressSanitizer and another way without it, and the firmware
uses the second layout. In that build, the targets' own checks are all
there is to rely on.

It takes its own turns among the heavy checks (tools/queued). The first
turn has the whole machine, to build the targets, which uses every
processor for a short while. The second is in the background, for the
runs, which are in no hurry and hold nothing else up there. In the
background a run has the lowest priority the machine has, and as many runs
proceed at once as the background has processors: two on a Mac with two
efficiency cores. So a run tries far fewer inputs in its minute than it
would with a processor to itself, about a ninth as many on a busy Mac, and
a pass over many targets takes a long time. To get further, give a pass
more time, which costs nobody anything, or start it in an ordinary turn,
where it does all of its work at the ordinary priority and holds up what
such a turn holds up. It then builds with as many processors as that turn
has, and makes no more runs at once:

    tools/queued --cores 4 tools/fuzz.py --time 600 svg

What it leaves, in .fuzz/ at the top of the repository (which git
ignores):

    .fuzz/corpus/<target>/   the inputs the engine has kept, which the next
                             run starts from: the more runs have added to
                             it, the further a run gets
    .fuzz/found/<target>/    each input that made a target fail, in a
                             folder named after the build it failed in
    .fuzz/logs/              what each run printed

Before a run tries anything new, the engine replays every input kept for
the target, however long that takes. So the summary counts the inputs that
each run replayed and the ones that it tried after them. Where no run found
anything and a run only replayed, the script exits with 3, because that run
looked for nothing new. The kept inputs grow with every run, and most of
them come to reach nothing that smaller ones do not reach. --merge has the
engine reduce them to a set that reaches the same code in both builds.
Where the engine cannot finish the merge, within the time that --time
allows each target or because an input makes the target fail, the script
leaves that target's inputs as they were, says so, and exits with 1.

For each input that made a target fail, the last lines of the summary
explain how to reproduce the failure in the build it failed in, and how to
reduce the input to the smallest one that still fails. An input can fail
in one build and pass in the other, so --shrink reduces it in a build
where it fails: the build whose folder holds it, if it fails there, or
else the first build in which it fails. Once the fault is fixed, that
small input goes into tests/fuzz/inputs/<target>/ under a name that
begins with found-, and the tests run it from then on.

It needs the LLVM whose major version tools/llvm-version names, which the
format and tidy checks need too: Apple's compiler has no fuzzing engine.
Set CLANG to use a specific clang.

When to run it: after a change to any of the readers, for its minute on
their targets. A workflow (.github/workflows/fuzz.yml, which runs this
script) makes the longer runs: five minutes per target for a pull request
that changes a reader, half an hour every night for main, and an hour or
more per target when someone starts it by hand, as before anyone considers
the work on a set of readers finished.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import contextlib
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / ".fuzz"
FUZZ = ROOT / "tests" / "fuzz"
INPUTS = FUZZ / "inputs"


def read_targets(table: Path) -> tuple[dict[str, int], dict[str, Path]]:
    """Reads the list of the targets, which describes its columns. Returns the longest input, in bytes, that the
    engine may make for each target, and the dictionary of each target that has one."""
    longest, dictionaries = {}, {}
    for number, line in enumerate(table.read_text(encoding="utf-8").splitlines(), start=1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split()
        if len(fields) < 4 or not fields[1].isdigit() or fields[0] in longest:
            sys.exit(f"error: {table}:{number} is not a target's name, length, dictionary and libraries, "
                     f"or names a target twice: {line}")
        name, length, dictionary = fields[:3]
        longest[name] = int(length)
        if dictionary != "-":
            dictionaries[name] = table.parent / f"{dictionary}.dict"
    return longest, dictionaries


TARGETS, DICTIONARIES = read_targets(FUZZ / "targets.txt")

BUILDS = ("fuzz", "fuzz-noasan")

# The engine reports an input that keeps a target busy this long, in
# seconds, as one that does not end.
INPUT_TIMEOUT = 10

# How long a run lasts where --time does not say, and how long the merge of
# one target's kept inputs may take at the most, in seconds. A merge runs
# every kept input once in each build, one build after the other, which can
# take a runner of the workflow longer than a quarter of an hour.
RUN_SECONDS = 60
MERGE_SECONDS = 3000

# What the script exits with where no run found anything and a run only
# replayed the kept inputs. The workflow tells this from a failure (1).
ONLY_REPLAYED = 3

# How many targets one job of the workflow fuzzes (.github/workflows/fuzz.yml).
# Four targets are eight runs, which a runner's four processors do four at a
# time: a job fuzzes for twice the seconds requested.
GROUP = 4


def find_clang() -> Path:
    """The clang of the pinned LLVM version, which is not Apple's."""
    major = (ROOT / "tools" / "llvm-version").read_text().strip()
    candidates = [
        os.environ.get("CLANG", ""),
        f"clang-{major}",
        f"/opt/homebrew/opt/llvm@{major}/bin/clang",
        "/opt/homebrew/opt/llvm/bin/clang",
        f"/usr/local/opt/llvm@{major}/bin/clang",
        f"/usr/lib/llvm-{major}/bin/clang",
        "clang",
    ]
    seen = []
    for candidate in candidates:
        path = shutil.which(candidate) if candidate else None
        if not path:
            continue
        version = subprocess.run([path, "--version"], capture_output=True, text=True, check=False).stdout
        first = version.splitlines()[0] if version else ""
        if "Apple" not in first and re.search(rf"version {major}\.", first):
            return Path(path)
        seen.append(f"{candidate} ({first})")
    found = f" Found: {'; '.join(seen)}." if seen else ""
    sys.exit(f"error: LLVM's clang {major} is required (tools/llvm-version).{found}")


def turn_cores() -> int | None:
    """How many processors this script's turn has (tools/queued), or None
    when it takes no turn, as in the workflow."""
    turn = os.environ.get("BN_QUEUE_TURN_CORES", "")
    return int(turn) if turn.isdigit() and int(turn) > 0 else None


def groups(asked: list[str]) -> list[dict]:
    """The jobs of the workflow that fuzz the targets `asked`, or every
    target if there are none.

    The whole list of targets divides into groups of GROUP, in its own
    order, and each group has a number. A job fuzzes the targets asked for
    in one group, and has that group's number, whichever targets were asked
    for. The workflow keeps the inputs the engine has kept for a group under
    its number, all its targets' together, so a run of a few named targets
    brings back the inputs of the groups they belong to and saves them
    again with the rest of each group's."""
    everything = list(TARGETS)
    jobs = []
    for at in range(0, len(everything), GROUP):
        chosen = [target for target in everything[at : at + GROUP] if not asked or target in asked]
        if chosen:
            jobs.append({"number": at // GROUP + 1, "targets": " ".join(chosen)})
    return jobs


def build(clang: Path) -> None:
    """Configures and builds the fuzz targets, in both builds, with no more
    processors than this script's turn has."""
    cores = turn_cores()
    parallel = ["--parallel", str(cores)] if cores else []
    for preset in BUILDS:
        # The C++ compiler is in the same folder as the C compiler, with ++
        # added to its name.
        configure = [
            "cmake", "--preset", preset,
            f"-DCMAKE_C_COMPILER={clang}",
            f"-DCMAKE_CXX_COMPILER={clang.with_name(clang.name.replace('clang', 'clang++', 1))}",
        ]
        for command in (configure, ["cmake", "--build", "--preset", preset, *parallel]):
            done = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, check=False)
            if done.returncode != 0:
                sys.stderr.write(done.stdout + done.stderr)
                sys.exit(f"error: `{' '.join(command)}` failed.")


def program(preset: str, target: str) -> Path:
    return ROOT / "build" / preset / "tests" / "fuzz" / f"fuzz_{target}"


def run_one(preset: str, target: str, seconds: int) -> dict:
    """Runs one target in one build for `seconds`, and reads what it printed."""
    corpus = WORK / "corpus" / target
    found = WORK / "found" / target / preset
    log = WORK / "logs" / f"{target}-{preset}.log"
    for directory in (corpus, found, log.parent):
        directory.mkdir(parents=True, exist_ok=True)
    before = set(found.iterdir())
    command = [
        str(program(preset, target)),
        f"-max_total_time={seconds}",
        f"-timeout={INPUT_TIMEOUT}",
        f"-max_len={TARGETS[target]}",
        f"-artifact_prefix={found}/",
        "-print_final_stats=1",
    ]
    if target in DICTIONARIES:
        command.append(f"-dict={DICTIONARIES[target]}")
    # The engine saves the inputs it keeps in the first directory. It reads
    # the repository's inputs and leaves them unchanged.
    command += [str(corpus), str(INPUTS / target)]
    started = time.monotonic()
    with log.open("w") as out:
        done = subprocess.run(command, cwd=ROOT, stdout=out, stderr=subprocess.STDOUT, check=False)
    text = log.read_text(errors="replace")

    def stat(name: str) -> int:
        match = re.search(rf"stat::{name}:\s+(\d+)", text)
        return int(match.group(1)) if match else 0

    # The engine prints this line, which begins with how many inputs it has
    # run, once it has replayed the kept inputs. A run that ended before the
    # line did nothing but replay.
    replay_ended = re.search(r"^#(\d+)\s+INITED\b", text, re.MULTILINE)
    executed = stat("number_of_executed_units")
    replayed = min(int(replay_ended.group(1)), executed) if replay_ended else executed

    return {
        "preset": preset,
        "target": target,
        "code": done.returncode,
        "seconds": time.monotonic() - started,
        "replayed": replayed,
        "tried": executed - replayed,
        "kept": stat("new_units_added"),
        "found": sorted(set(found.iterdir()) - before),
        "log": log,
    }


def started_by(process: int) -> list[int]:
    """The processes that a process started, and those that they started, as far as they are still running."""
    listed = subprocess.run(["ps", "-A", "-o", "pid=,ppid="], capture_output=True, text=True, check=True).stdout
    parents = [tuple(map(int, line.split())) for line in listed.splitlines()]
    family = [process]
    for member in family:  # The list grows while the loop goes through it.
        family += [child for child, parent in parents if parent == member]
    return family[1:]


def run_within(command: list[str], log: Path, seconds: float) -> int | None:
    """Runs a command for `seconds` at the most, writes what it prints to a log, and returns its exit code, or None if
    it did not end in time. The function then stops it, and every process that it started: the engine does a merge's
    work in a process of its own."""
    with log.open("w") as out:
        running = subprocess.Popen(command, cwd=ROOT, stdout=out, stderr=subprocess.STDOUT)
        try:
            return running.wait(timeout=max(seconds, 0))
        except subprocess.TimeoutExpired:
            for process in [running.pid, *started_by(running.pid)]:
                with contextlib.suppress(ProcessLookupError):  # It has ended since.
                    os.kill(process, signal.SIGKILL)
            running.wait()
            return None


def merge_one(target: str, seconds: int) -> dict:
    """Reduces the inputs kept for one target to a set that reaches the same code in both builds, in `seconds` at the
    most.

    The engine writes the reduced set into a new folder. The function replaces the kept inputs with that set only once
    both merges have ended, and then adds the set's inputs before it deletes any other. So whatever stops the merge,
    and whenever, the kept inputs still reach what they reached."""
    corpus = WORK / "corpus" / target
    merged = WORK / "merged" / target
    kept = {path.name for path in corpus.iterdir() if path.is_file()} if corpus.is_dir() else set()
    result = {"target": target, "before": len(kept), "after": len(kept), "problem": "", "log": None}
    if not kept:
        return result
    shutil.rmtree(merged, ignore_errors=True)
    merged.mkdir(parents=True)
    (WORK / "logs").mkdir(parents=True, exist_ok=True)
    deadline = time.monotonic() + seconds
    # The faster build first. The engine then adds to the set only what
    # reaches something more in the other build.
    for preset in reversed(BUILDS):
        log = result["log"] = WORK / "logs" / f"{target}-merge-{preset}.log"
        # The engine would resume from the control file of an earlier merge.
        control = merged.with_name(f"{target}-{preset}.control")
        control.unlink(missing_ok=True)
        code = run_within([
            str(program(preset, target)),
            "-merge=1",
            f"-merge_control_file={control}",
            f"-timeout={INPUT_TIMEOUT}",
            f"-max_len={TARGETS[target]}",
            str(merged),
            str(corpus),
        ], log, deadline - time.monotonic())
        control.unlink(missing_ok=True)
        # The engine starts another attempt when an input makes the target
        # fail, and leaves that input out of the set.
        attempts = re.search(r"MERGE-OUTER: succ\w+ in (\d+) attempt", log.read_text(errors="replace"))
        if code is None:
            result["problem"] = f"the merge did not end within {seconds} s"
        elif code != 0 or not attempts:
            result["problem"] = f"the merge itself failed in the {preset} build"
        elif attempts.group(1) != "1":
            result["problem"] = f"an input makes the target fail in the {preset} build"
        if result["problem"]:
            break
    reduced = {path.name for path in merged.iterdir()}
    if not result["problem"] and not reduced:
        result["problem"] = "the merge kept nothing"
    if not result["problem"]:
        for name in reduced - kept:
            (merged / name).replace(corpus / name)
        for name in kept - reduced:
            (corpus / name).unlink()
        result["after"] = len(reduced)
    shutil.rmtree(merged, ignore_errors=True)
    return result


def merge(targets: list[str], seconds: int, at_once: int) -> int:
    """Reduces the inputs kept for each target, and reports what became of them."""
    print(f"Merging the inputs kept for {len(targets)} targets, {seconds} s each at the most, {at_once} at once ...",
          flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=at_once) as pool:
        results = list(pool.map(lambda target: merge_one(target, seconds), targets))
    print()
    print(f"{'target':<12} {'kept before':>12} {'kept now':>12}  result")
    for result in results:
        outcome = "nothing to merge" if result["before"] == 0 else "merged"
        if result["problem"]:
            outcome = f"NOT MERGED, all kept: {result['problem']} (see {result['log'].relative_to(ROOT)})"
        print(f"{result['target']:<12} {result['before']:>12,} {result['after']:>12,}  {outcome}")
    return 1 if any(result["problem"] for result in results) else 0


def fails(preset: str, target: str, path: Path) -> bool:
    """Whether `path` makes `target` fail in a build."""
    command = [str(program(preset, target)), f"-timeout={INPUT_TIMEOUT}", str(path)]
    done = subprocess.run(command, cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    return done.returncode != 0


def shrink(target: str, path: Path, seconds: int) -> None:
    """Reduces an input that makes `target` fail to a small one that still does.

    An input can fail in one build and pass in the other: the heap inside a
    block is laid out differently in each. So the function reduces the input
    in a build where it fails: the build whose folder of .fuzz/found/ holds
    it, if it fails there, or else the first build in which it fails.
    """
    if not path.is_file():
        sys.exit(f"error: {path} is not a file.")
    if not all(program(preset, target).exists() for preset in BUILDS):
        build(find_clang())
    builds = sorted(BUILDS, key=lambda preset: preset != path.resolve().parent.name)
    preset = next((preset for preset in builds if fails(preset, target, path)), None)
    if preset is None:
        sys.exit(f"error: {path} does not make fuzz_{target} fail in any build ({', '.join(BUILDS)}).")
    small = path.with_name(path.name + ".small")
    command = [
        str(program(preset, target)),
        "-minimize_crash=1",
        f"-max_total_time={seconds}",
        f"-timeout={INPUT_TIMEOUT}",
        f"-exact_artifact_path={small}",
        str(path),
    ]
    subprocess.run(command, cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    if not small.exists():
        sys.exit(f"error: the engine wrote no reduced input in {seconds} s, "
                 f"though {path} fails in the {preset} build.")
    print(f"{small} ({small.stat().st_size} bytes, from {path.stat().st_size})")
    print(f"  it fails in the {preset} build: {program(preset, target).relative_to(ROOT)} {small}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("targets", nargs="*", metavar="TARGET", help="the targets to run (default: all)")
    parser.add_argument("--time", type=int, metavar="SECONDS",
                        help=f"how long each run lasts (default {RUN_SECONDS}), or, with --merge, how long the merge of "
                             f"one target's inputs may take at the most (default {MERGE_SECONDS})")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2), metavar="N",
                        help="how many runs to make at once (default: all but two of the processors, "
                             "and no more than the queue's turn has)")
    parser.add_argument("--list", action="store_true", help="print the names of the targets and exit")
    parser.add_argument("--groups", action="store_true",
                        help="print, as JSON, the jobs in which the workflow fuzzes the TARGETs, each with the number "
                             "of its group of the whole list, and exit")
    parser.add_argument("--merge", action="store_true",
                        help="fuzz nothing, and reduce the inputs kept for each of the TARGETs to a set that reaches the "
                             "same code")
    parser.add_argument("--shrink", metavar="FILE", type=Path,
                        help="reduce FILE, an input that makes the one named TARGET fail, to a smaller input in "
                             "FILE.small, in the build where it fails")
    # Options that this script passes to itself, from one turn of the machine
    # to the next.
    parser.add_argument("--only-build", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--built", action="store_true", help=argparse.SUPPRESS)
    arguments = parser.parse_args()

    if arguments.list:
        print("\n".join(TARGETS))
        return 0
    unknown = [target for target in arguments.targets if target not in TARGETS]
    if unknown:
        sys.exit(f"error: no such target: {', '.join(unknown)}. The targets are: {', '.join(TARGETS)}.")
    if arguments.groups:
        print(json.dumps(groups(arguments.targets)))
        return 0
    if arguments.shrink and len(arguments.targets) != 1:
        sys.exit("error: --shrink requires exactly one TARGET, the one that the input is for.")
    if arguments.shrink and arguments.merge:
        sys.exit("error: --shrink and --merge do different work: ask for one of them.")
    seconds = arguments.time if arguments.time is not None else MERGE_SECONDS if arguments.merge else RUN_SECONDS
    targets = arguments.targets or list(TARGETS)
    runs = [(preset, target) for target in targets for preset in BUILDS]
    # Run no more at once than this script's turn has processors. A merge
    # goes through the two builds one after the other.
    jobs = min(arguments.jobs, turn_cores() or arguments.jobs)
    at_once = max(1, min(jobs, len(targets) if arguments.merge else len(runs)))

    # One heavy check runs at a time on a machine: this script waits for its
    # turn (tools/queued explains how), and starts again from the top when it
    # gets it. Fuzzing takes two turns. Building the targets uses every
    # processor, so it has the whole machine. The runs are in no hurry and
    # are not being timed, so they have their turn in the background, where
    # they hold up nothing that is in a hurry or being timed: one of the
    # background's processors for each run, and no more runs at once than
    # the turn allows. When a command that already holds a turn starts this
    # script, the script does all of its work in that turn.
    if not {"heavy", "background"} & set(os.environ.get("BN_QUEUE_HELD", "").split(":")):
        here = Path(__file__).resolve()
        queued = [sys.executable, str(here.parent / "queued")]
        this = [sys.executable, str(here)]
        if arguments.shrink or arguments.only_build:
            os.execv(sys.executable, [*queued, *this, *sys.argv[1:]])
        if not arguments.built:
            built = subprocess.run([*queued, *this, "--only-build"], check=False).returncode
            if built != 0:
                return built
        passed = [argument for argument in sys.argv[1:] if argument != "--built"]
        os.execv(sys.executable, [*queued, "--background", "--cores", str(at_once), *this, "--built", *passed])
    if arguments.shrink:
        shrink(arguments.targets[0], arguments.shrink, seconds)
        return 0

    if not arguments.built:
        clang = find_clang()
        print(f"Building the fuzz targets with {clang} ...", flush=True)
        build(clang)
        if arguments.only_build:
            return 0

    if arguments.merge:
        return merge(targets, seconds, at_once)

    print(f"Fuzzing {len(targets)} targets in {len(BUILDS)} builds, {seconds} s each, "
          f"{at_once} at once ...", flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=at_once) as pool:
        results = list(pool.map(lambda run: run_one(run[0], run[1], seconds), runs))

    print()
    print(f"{'target':<12} {'build':<12} {'replayed':>9} {'inputs tried':>13} {'kept':>6}  result")
    failed = []
    only_replayed = []
    for result in results:
        if result["found"]:
            outcome = f"FOUND {len(result['found'])}"
            failed.append(result)
        elif result["code"] != 0:
            outcome = f"the run itself failed (see {result['log'].relative_to(ROOT)})"
            failed.append(result)
        elif result["tried"] == 0:
            outcome = "NOTHING TRIED: it only replayed"
            only_replayed.append(result)
        else:
            outcome = "nothing found"
        print(f"{result['target']:<12} {result['preset']:<12} {result['replayed']:>9,} {result['tried']:>13,} "
              f"{result['kept']:>6}  {outcome}")

    for result in failed:
        for path in result["found"]:
            replay = program(result["preset"], result["target"]).relative_to(ROOT)
            print(f"\n{path.relative_to(ROOT)}")
            print(f"  to reproduce it:  {replay} {path.relative_to(ROOT)}")
            print(f"  to reduce it:     tools/fuzz.py --shrink {path.relative_to(ROOT)} {result['target']}")
    if only_replayed:
        print(f"\n{len(only_replayed)} of {len(results)} runs tried nothing new: replaying the inputs kept for the target "
              f"took all of their {seconds} s. Give them more (--time), or reduce the kept inputs (--merge).")
    elif not failed:
        print(f"\nNothing found. The inputs that the engine kept are in {(WORK / 'corpus').relative_to(ROOT)}/.")
    return 1 if failed else ONLY_REPLAYED if only_replayed else 0


if __name__ == "__main__":
    sys.exit(main())
