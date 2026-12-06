#!/usr/bin/env python3
"""Fuzzes: runs the fuzz targets with a fuzzing engine and says what it found.

A fuzz target (tests/fuzz) puts whatever bytes it is given through one
reader of untrusted input and ends the program if the reader goes wrong.
In an ordinary build the targets only go through the inputs kept in the
repository. This builds them with LLVM's fuzzing engine, libFuzzer, which
makes up new inputs, keeps each one that reaches code no input reached
before, and goes on from those for as long as it is given.

    tools/fuzz.py                  every target, a minute each
    tools/fuzz.py --time 3600      an hour each
    tools/fuzz.py xml zip          only those two
    tools/fuzz.py --list           the names of the targets

Each target is run in two builds, side by side:

    fuzz          with AddressSanitizer and UndefinedBehaviorSanitizer
    fuzz-noasan   with UndefinedBehaviorSanitizer only

The second is there because the heap inside a block (core/region_heap.h),
which the XML parser's memory comes from, is laid out one way with
AddressSanitizer and another way without, and the firmware has it the
second way. There the targets' own checks are what there is to go by.

It takes its turns among the heavy checks by itself (tools/queued): one
with the whole machine to build the targets, which takes every processor
for a little while, and then one in the background for the runs, which
are in no hurry and hold nothing else up there. In the background a run
has the lowest priority the machine gives, and as many go on at once as
the background has processors, two on a Mac with two efficiency cores:
so a run tries far fewer inputs in its minute than it would on a
processor to itself, about a ninth as many on a Mac that is busy, and a
pass over many targets is long. A pass that is to get further is given
more time, which costs nobody anything; or it is started in a turn of
the ordinary kind, where it does all of its work at the ordinary
priority and holds up what such a turn holds up:

    tools/queued --cores 4 tools/fuzz.py --time 600 svg

What it leaves behind, in .fuzz/ at the top of the repository (which git
ignores):

    .fuzz/corpus/<target>/   the inputs the engine has kept, which the next
                             run starts from: the longer this has been
                             built up, the further a run gets
    .fuzz/found/<target>/    each input that made a target fail, under
                             the name of the build it failed in
    .fuzz/logs/              what each run printed

For an input that was found, the last lines of the summary say how to see
the failure again, and how to cut the input down to the least that still
fails. Once the fault is mended, that small input goes into
tests/fuzz/inputs/<target>/ under a name beginning found-, where the tests
take it from then on.

It needs the LLVM whose major version is in tools/llvm-version, which the
format and tidy checks need too: Apple's compiler has no fuzzing engine.
Set CLANG to use a specific clang.

When to run it: after a change to any of the readers, for its minute on
their targets. The longer runs are a workflow's (.github/workflows/fuzz.yml,
which runs this): five minutes a target for a pull request that changes a
reader, half an hour every night for main, and an hour or more a target
when it is started by hand, as before the work on a set of readers is
called finished.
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

# Each target, and the longest input the engine is to make for it, in
# bytes. Long enough to hold what the target is for (a ZIP file with a few
# entries, a document of several of the parser's pieces, a drawing with
# path data too long to be held); the longer the inputs, the fewer of them
# a run gets through.
TARGETS = {
    "inflate": 8192,
    "zip": 16384,
    "bundle": 8192,
    "book_bundle": 16384,
    "place_file": 2048,
    "segment": 32768,
    "xml": 16384,
    "package": 16384,
    "toc": 16384,
    "css": 16384,
    "css_rules": 8192,
    "document_sheets": 8192,
    "chapter_import": 16384,
    "mark_composer": 4096,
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
    "outline": 1024,
}

# Pieces of XML, of CSS, of SVG, of PNG, of GIF and of JPEG that the readers look for, which
# the engine would be a long time coming to by changing bytes. For the
# targets that read each.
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

# An input that keeps a target busy this long, in seconds, is reported as
# one that does not end.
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
        # The C++ compiler is beside the C one, under the same name with ++.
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
    # What the engine keeps goes into the first directory. The repository's
    # inputs are read and left as they are.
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


def shrink(target: str, path: Path, seconds: int) -> None:
    """Cuts an input that makes `target` fail down to a small one that still does."""
    preset = BUILDS[0]
    if not program(preset, target).exists():
        build(find_clang())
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
    if small.exists():
        print(f"{small} ({small.stat().st_size} bytes, from {path.stat().st_size})")
    else:
        sys.exit(f"error: {path} does not make fuzz_{target} fail in the {preset} build.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("targets", nargs="*", metavar="TARGET", help="the targets to run (default: all)")
    parser.add_argument("--time", type=int, default=60, metavar="SECONDS", help="how long each run lasts (default 60)")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2), metavar="N",
                        help="how many runs go on at once (default: all but two of the processors, "
                             "and no more than the turn it is given has)")
    parser.add_argument("--list", action="store_true", help="print the names of the targets and stop")
    parser.add_argument("--shrink", metavar="FILE", type=Path,
                        help="cut down an input that makes the one TARGET named fail, to FILE.small")
    # What this script tells itself, from one turn of the machine to the next.
    parser.add_argument("--only-build", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--built", action="store_true", help=argparse.SUPPRESS)
    arguments = parser.parse_args()

    if arguments.list:
        print("\n".join(TARGETS))
        return 0
    unknown = [target for target in arguments.targets if target not in TARGETS]
    if unknown:
        sys.exit(f"error: no such target: {', '.join(unknown)}. There are: {', '.join(TARGETS)}.")
    if arguments.shrink and len(arguments.targets) != 1:
        sys.exit("error: --shrink wants the one target the input is for.")
    targets = arguments.targets or list(TARGETS)
    runs = [(preset, target) for target in targets for preset in BUILDS]
    # No more at once than the turn this has been given has processors for.
    turn = os.environ.get("BN_QUEUE_TURN_CORES", "")
    jobs = min(arguments.jobs, int(turn)) if turn.isdigit() and int(turn) > 0 else arguments.jobs
    at_once = max(1, min(jobs, len(runs)))

    # One heavy check at a time on a machine: this waits for its turn
    # (tools/queued says how), and starts again from the top when it has it.
    # Fuzzing takes two. Building the targets takes every processor, and has
    # the whole machine. The runs are in no hurry and are not being timed,
    # so they have theirs in the background, where they hold up nothing that
    # is: one processor each of those the background has, and no more of
    # them at once than it gives. Started by a command that is having a
    # turn already, it does all of it in that turn.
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
            replay = program("host", result["target"]).relative_to(ROOT)
            print(f"\n{path.relative_to(ROOT)}")
            print(f"  to see it fail:   {replay} {path.relative_to(ROOT)}")
            print(f"  to cut it down:   tools/fuzz.py --shrink {path.relative_to(ROOT)} {result['target']}")
    if not failed:
        print(f"\nNothing found. The inputs kept are in {(WORK / 'corpus').relative_to(ROOT)}/.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
