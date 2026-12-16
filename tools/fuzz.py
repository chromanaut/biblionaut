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
    tools/fuzz.py --list           the names of the targets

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
such a turn holds up:

    tools/queued --cores 4 tools/fuzz.py --time 600 svg

What it leaves, in .fuzz/ at the top of the repository (which git
ignores):

    .fuzz/corpus/<target>/   the inputs the engine has kept, which the next
                             run starts from: the more runs have added to
                             it, the further a run gets
    .fuzz/found/<target>/    each input that made a target fail, in a
                             folder named after the build it failed in
    .fuzz/logs/              what each run printed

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
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / ".fuzz"
INPUTS = ROOT / "tests" / "fuzz" / "inputs"

# Each target, and the longest input that the engine may generate for it,
# in bytes. Each length is enough to hold what the target needs (a ZIP file
# with a few entries, a document made of several of the parser's pieces, a
# drawing with path data too long to hold, an outline with more points than
# OutlineReader accepts, at two bytes or more a point). The longer the
# inputs, the fewer of them a run gets through. The engine reads only the
# start of a kept input that is longer, so every input kept in
# tests/fuzz/inputs/ fits its target's length (e2e.FuzzSeeds checks).
TARGETS = {
    "inflate": 8192,
    "zip": 16384,
    "bundle": 8192,
    "book_bundle": 16384,
    "place_file": 2048,
    "settings_file": 2048,
    "segment": 32768,
    "xml": 16384,
    "package": 16384,
    "toc": 16384,
    "css": 16384,
    "css_rules": 8192,
    "document_sheets": 8192,
    "chapter_import": 16384,
    "mark_composer": 4096,
    "text_caser": 4096,
    "region_heap": 3072,
    "hyphenator": 4096,
    "paragraph": 4096,
    "face_measure": 512,
    "face_setting": 1024,
    "line_placer": 1024,
    "list_marker": 16,
    "chapter_pager": 16384,
    "svg_tags": 4096,
    "svg_sheet": 4096,
    "svg_values": 256,
    "svg_path": 2048,
    "svg": 8192,
    "png": 8192,
    "gif": 8192,
    "jpeg": 8192,
    "picture_size": 4096,
    "scale": 4096,
    "picture_cache": 4096,
    "picture_maker": 8192,
    "font": 4096,
    "outline": 4096,
}

# Pieces of XML, CSS, SVG, PNG, GIF and JPEG that the readers look for,
# which the engine would take a long time to reach by mutating bytes. Each
# dictionary serves the targets that read its format.
XML_PIECES = ROOT / "tests" / "fuzz" / "xml.dict"
CSS_PIECES = ROOT / "tests" / "fuzz" / "css.dict"
CSS_RULES_PIECES = ROOT / "tests" / "fuzz" / "css_rules.dict"
SHEETS_PIECES = ROOT / "tests" / "fuzz" / "document_sheets.dict"
IMPORT_PIECES = ROOT / "tests" / "fuzz" / "chapter_import.dict"
SVG_PIECES = ROOT / "tests" / "fuzz" / "svg.dict"
PNG_PIECES = ROOT / "tests" / "fuzz" / "png.dict"
GIF_PIECES = ROOT / "tests" / "fuzz" / "gif.dict"
JPEG_PIECES = ROOT / "tests" / "fuzz" / "jpeg.dict"
DICTIONARIES = {
    "png": PNG_PIECES,
    "gif": GIF_PIECES,
    "jpeg": JPEG_PIECES,
    "picture_maker": PNG_PIECES,
    "xml": XML_PIECES,
    "package": XML_PIECES,
    "toc": XML_PIECES,
    "book_bundle": XML_PIECES,
    "css": CSS_PIECES,
    "css_rules": CSS_RULES_PIECES,
    "document_sheets": SHEETS_PIECES,
    "chapter_import": IMPORT_PIECES,
    "svg_tags": SVG_PIECES,
    "svg_sheet": SVG_PIECES,
    "svg_values": SVG_PIECES,
    "svg_path": SVG_PIECES,
    "svg": SVG_PIECES,
}

BUILDS = ("fuzz", "fuzz-noasan")

# The engine reports an input that keeps a target busy this long, in
# seconds, as one that does not end.
INPUT_TIMEOUT = 10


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


def build(clang: Path) -> None:
    """Configures and builds the fuzz targets, in both builds."""
    for preset in BUILDS:
        # The C++ compiler is in the same folder as the C compiler, with ++
        # added to its name.
        configure = [
            "cmake", "--preset", preset,
            f"-DCMAKE_C_COMPILER={clang}",
            f"-DCMAKE_CXX_COMPILER={clang.with_name(clang.name.replace('clang', 'clang++', 1))}",
        ]
        for command in (configure, ["cmake", "--build", "--preset", preset]):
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

    return {
        "preset": preset,
        "target": target,
        "code": done.returncode,
        "seconds": time.monotonic() - started,
        "runs": stat("number_of_executed_units"),
        "kept": stat("new_units_added"),
        "found": sorted(set(found.iterdir()) - before),
        "log": log,
    }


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
    parser.add_argument("--time", type=int, default=60, metavar="SECONDS", help="how long each run lasts (default 60)")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2), metavar="N",
                        help="how many runs to make at once (default: all but two of the processors, "
                             "and no more than the queue's turn has)")
    parser.add_argument("--list", action="store_true", help="print the names of the targets and exit")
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
    if arguments.shrink and len(arguments.targets) != 1:
        sys.exit("error: --shrink requires exactly one TARGET, the one that the input is for.")
    targets = arguments.targets or list(TARGETS)
    runs = [(preset, target) for target in targets for preset in BUILDS]
    # Run no more at once than this script's turn has processors.
    turn = os.environ.get("BN_QUEUE_TURN_CORES", "")
    jobs = min(arguments.jobs, int(turn)) if turn.isdigit() and int(turn) > 0 else arguments.jobs
    at_once = max(1, min(jobs, len(runs)))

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
        shrink(arguments.targets[0], arguments.shrink, arguments.time)
        return 0

    if not arguments.built:
        clang = find_clang()
        print(f"Building the fuzz targets with {clang} ...", flush=True)
        build(clang)
        if arguments.only_build:
            return 0

    print(f"Fuzzing {len(targets)} targets in {len(BUILDS)} builds, {arguments.time} s each, "
          f"{at_once} at once ...", flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=at_once) as pool:
        results = list(pool.map(lambda run: run_one(run[0], run[1], arguments.time), runs))

    print()
    print(f"{'target':<12} {'build':<12} {'inputs tried':>13} {'kept':>6}  result")
    failed = []
    for result in results:
        if result["found"]:
            outcome = f"FOUND {len(result['found'])}"
            failed.append(result)
        elif result["code"] != 0:
            outcome = f"the run itself failed (see {result['log'].relative_to(ROOT)})"
            failed.append(result)
        else:
            outcome = "nothing found"
        print(f"{result['target']:<12} {result['preset']:<12} {result['runs']:>13,} {result['kept']:>6}  {outcome}")

    for result in failed:
        for path in result["found"]:
            replay = program(result["preset"], result["target"]).relative_to(ROOT)
            print(f"\n{path.relative_to(ROOT)}")
            print(f"  to reproduce it:  {replay} {path.relative_to(ROOT)}")
            print(f"  to reduce it:     tools/fuzz.py --shrink {path.relative_to(ROOT)} {result['target']}")
    if not failed:
        print(f"\nNothing found. The inputs that the engine kept are in {(WORK / 'corpus').relative_to(ROOT)}/.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
