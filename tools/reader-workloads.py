#!/usr/bin/env python3
"""Run scripted reading workloads on private cards and report desktop trace measurements."""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools"))
import scheduling  # noqa: E402
sys.path.insert(0, str(ROOT / "tests" / "e2e"))
from support import Failure, environment_with, expect, run  # noqa: E402

ALICE = "gutenberg/pg11-images-3.epub"
PICTURES = "gutenberg/pg28885-images-3.epub"
MOBY = "standard-ebooks/herman-melville_moby-dick.epub"
# The input scripts give each press's time in milliseconds since startup. Each
# run lasts long enough for the viewer to save the final page.
OPEN = "500:confirm"
TEXT = OPEN + ",1300:down"
# Each case has its books in library order, its input script, and its length in
# milliseconds.
CASES = {
    "library": ([ALICE, PICTURES] * 12, "800:down,1450:up,2100:confirm", 3400),
    "reading": ([ALICE], TEXT + ",1900:down,2500:down,3100:up,3700:up", 4800),
    "burst": ([ALICE], TEXT + ",1900:down:20,1940:down:20,1980:up:20,2020:up:20", 3200),
    "ahead": ([MOBY], OPEN + ",2800:right,3400:left", 4600),
    "pictures": ([PICTURES], OPEN, 2100),
    "reflow": ([ALICE], TEXT + ",1900:confirm,2170:down,2440:confirm,2710:right,2980:down,"
               "3250:left,3520:down,3790:down,4060:right,4330:back,4600:back", 5700),
    "switch": ([ALICE, PICTURES], OPEN + ",1400:confirm,2100:up,"
               "2800:confirm,3150:down,3500:confirm", 4800),
    "sleep": ([ALICE], OPEN + ",1350:down,1900:power:1000,3550:power:1000", 5500),
}
PAGE = re.compile(r"book: chapter (\d+) at (\d+\+\d+), \d+ lines?, \d+ glyphs?:")
SAVED = re.compile(r"book: its place is saved, chapter (\d+) at (\d+\+\d+),")


def positions(lines: list[str], pattern: re.Pattern) -> list[str]:
    return [f"{m[1]}:{m[2]}" for line in lines if (m := pattern.match(line))]


def check_path(name: str, boots: list[list[str]]) -> str:
    """Verify observable results, including the saved position and source of pictures."""
    expect(len(boots) == (2 if name == "sleep" else 1), f"unexpected number of boots: {len(boots)}")
    lines = boots[0]
    pages = positions(lines, PAGE)
    saved = positions(lines, SAVED)
    expect(pages and pages[0] == "1:0+0", f"missing first page: {pages}")
    if name in ("reading", "burst", "reflow", "sleep"):
        expect(len(pages) >= 2 and pages[1] == pages[-1] == "2:0+0"
               and all(page.startswith("2:") for page in pages[1:]),
               f"did not return to the start of the second chapter: {pages}")
        expect(saved and saved[-1] == pages[-1], f"unexpected saved places: {saved}")
    if name == "library":
        marks = [int(m[1]) for line in lines if (m := re.match(r"library: 24 books, the mark on (\d+)", line))]
        expect(2 in marks and marks[-1] == 1 and any(line.startswith("book: 0.epub:") for line in lines),
               f"unexpected library navigation: {marks}")
        expect(not any(line.startswith(("library: could not keep", "library: the card failed")) for line in lines),
               "library index error")
        expect(any(line.startswith("library: read 24 titles in ") for line in lines),
               "incomplete library title pass")
        return "24 books, second row and back"
    if name == "reading":
        expect(len(pages) == 6 and len(set(pages[1:4])) == 3 and pages[4:] == [pages[2], pages[1]],
               f"unexpected page sequence: {pages}")
        return "two pages out and back"
    if name == "burst":
        expect(any(page != pages[1] for page in pages[2:]), f"no forward movement in burst: {pages}")
        return "reversed to starting page"
    if name == "ahead":
        expect(pages == ["1:0+0", "2:0+0", "1:0+0"], f"chapter navigation failed: {pages}")
        expect(any("the viewer imports it ahead" in line for line in lines), "no background import observed")
        # The host's speed determines which chapter the viewer is importing when
        # the press arrives.
        for line in lines:
            if "a press ends the import ahead" in line:
                return "interrupted between chapters"
            if "a press abandons its import ahead" in line or "a press pauses its import ahead" in line:
                return "interrupted within a chapter"
            if "goes on with its import ahead" in line:
                return "took over the import"
        return "no interruption observed"
    if name.startswith("pictures-"):
        pictures = [line for line in lines if line.startswith("book: picture ")]
        source = "from the cache" if name == "pictures-warm" else "made from a JPEG"
        expect(any(source in line for line in pictures), f"expected {source}: {pictures}")
        return source
    if name == "reflow":
        changed = "menu: Text: Noto Sans, Small, Left, margin 9 px"
        setting = next((i for i, line in enumerate(lines) if changed in line), None)
        expect(setting is not None and len(pages) >= 3 and positions(lines[setting + 1:], PAGE),
               "missing changed text settings or redrawn page")
        return "sans, small, 9 px"
    if name == "switch":
        opened = [m[1] for line in lines if (m := re.match(r"book: (\d+\.epub): \d+ chapters,", line))]
        expect(opened == ["0.epub", "1.epub"] and pages == ["1:0+0", "1:0+0"],
               f"book switch failed: {opened}, {pages}")
        return "second book shown"
    if name == "sleep":
        resumed = positions(boots[1], PAGE)
        expect(any(line.startswith("book: asleep") for line in lines) and resumed and resumed[0] == saved[-1],
               f"did not wake at saved place: {resumed}")
        return "woke at saved place"
    raise Failure(f"unknown case: {name}")


def summaries(text: str) -> dict[int, dict]:
    """Return the table that `bn-trace --summary` printed for each boot."""
    tables = {}
    for part in text.split("=== boot ")[1:]:
        title, *rows = part.splitlines()
        table = {}
        for row in csv.DictReader(rows, delimiter="\t"):
            span = row.pop("span")
            table[span] = {key: int(value) for key, value in row.items()}
        tables[int(title.split()[0])] = table
    expect(tables and all("reader/app_turn" in table for table in tables.values()),
           "missing application turns, rebuild the desktop with -DBN_TRACE_LEVEL=3")
    return tables


def slow_turns(text: str, tables: dict[int, dict]) -> dict[int, list]:
    turns = {boot: [] for boot in tables}
    for line in text.splitlines():
        expect("incomplete" not in line, "incomplete slow turn")
        fields = {key: int(value) for key, value in (item.split("=") for item in line.split())}
        boot = fields.pop("boot")
        parts = {key: value for key, value in fields.items() if "/" in key or key == "other_us"}
        expect(sum(parts.values()) == fields["turn_us"], f"unaccounted turn time: {line}")
        turns[boot].append({"start_us": fields["start_us"], "turn_us": fields["turn_us"],
                            "screen_us": fields["screen_us"], "operations": parts})
    for boot, table in tables.items():
        expect(len(turns[boot]) == table["reader/app_turn"]["over_5ms"], "slow turn count mismatch")
    return turns


def check_jobs(name: str, mode: str, jobs: dict) -> None:
    allowed = scheduling.CLIENTS[mode]
    expect(jobs.keys() <= allowed, f"unexpected clients in {mode} mode: {sorted(jobs.keys() - allowed)}")
    # Require worker steps only in the cases that always give the client work. A
    # warm picture, for example, may come from the cache.
    required = {"pictures-cold": "picture", "ahead": "import"}.get(name)
    if required in allowed:
        expect(required in jobs and jobs[required]["steps"] > 0, f"no {required} worker steps in {name}")


def analyze(name: str, folder: Path, mode: str = "serial") -> dict:
    tables = summaries((folder / "summary.tsv").read_text(encoding="utf-8"))
    turns = slow_turns((folder / "slow.txt").read_text(encoding="utf-8"), tables)
    events = json.loads((folder / "timeline.json").read_bytes())["traceEvents"]
    processes = {e["pid"]: e["args"]["name"] for e in events if e["name"] == "process_name"}
    expect(len(processes) == len(tables), "missing timing report for a boot")
    for event in events:
        if event["ph"] == "C" and event["name"] in ("trace_dropped", "stream_lost"):
            expect(event["args"]["value"] == 0, f"capture lost data: {event['name']}")
    boots = []
    logs = []
    for (pid, version), (boot, table) in zip(processes.items(), tables.items()):
        expect(version.endswith(f"(boot {boot})"), "timeline and timing report disagree on boot number")
        lines = [e["name"] for e in events if e["pid"] == pid and e.get("cat") == "log"]
        logs.append(lines)
        boots.append({
            "boot": boot, "version": version, "pages": positions(lines, PAGE),
            "saved": positions(lines, SAVED),
            "drawn_ahead": sum("drawn ahead in " in line for line in lines),
            "imports": sum(bool(re.match(r"book: chapter \d+ imported in ", line)) for line in lines),
            "cache_hits": sum(line.startswith("book: picture ") and "from the cache" in line for line in lines),
            "spans": table, "slow_turns": turns[boot],
            "scheduling": scheduling.summarize(e for e in events if e["pid"] == pid),
        })
    outcome = check_path(name, logs)
    for boot in boots:
        check_jobs(name, mode, boot["scheduling"]["jobs"])
    if name in ("reading", "burst"):
        # Both scripts begin with Confirm and Down, to enter the chapter. Report
        # only the later presses.
        for metric in ("press_to_refresh", "press_to_shown"):
            responses = sorted((e["ts"], e["args"]["button"], e["dur"]) for e in events
                               if e.get("cat") == "reader" and e["name"] == metric)
            expect([button for _, button, _ in responses[:2]] == [1, 5], f"missing opening {metric}")
            boots[0][metric] = [duration for _, _, duration in responses[2:]]
    return {"outcome": outcome, "boots": boots}


def invoke(command: list, env: dict | None = None) -> subprocess.CompletedProcess:
    result = run(*command, env=env, timeout=60)
    if result.returncode:
        detail = result.stderr.decode("utf-8", "replace")[-600:]
        raise Failure(f"{command[0]} exited with {result.returncode}: {detail}")
    return result


def capture(build: Path, folder: Path, card: Path, name: str, inputs: str, duration: int, mode: str) -> dict:
    suffix = ".exe" if os.name == "nt" else ""
    app = build / "app/desktop" / ("biblionaut-desktop" + suffix)
    trace = build / "tools/trace" / ("bn-trace" + suffix)
    binary = folder / "trace.bin"
    settings = {"BN_BOOK": build / "fonts/fonts.bnfn", "BN_STORAGE": card, "BN_SERIAL_OUT": binary,
                "BN_DEVICE": "x4", "BN_DISPLAY_SPEED": 10, "BN_INPUT": inputs}
    if "picture" in scheduling.CLIENTS[mode]:
        settings["BN_PICTURE_JOBS"] = 1
    if "import" in scheduling.CLIENTS[mode]:
        settings["BN_IMPORT_JOBS"] = 1
    if name == "sleep":
        settings["BN_ON_BATTERY"] = 1
    app_run = invoke([app, "--run-ms", duration], environment_with(settings))
    (folder / "desktop.log").write_bytes(app_run.stdout + app_run.stderr)
    summary = invoke([trace, binary, "--summary", "--out", folder / "timeline.json"])
    (folder / "summary.tsv").write_bytes(summary.stdout)
    (folder / "decoder.log").write_bytes(summary.stderr)
    expect(b"warning:" not in summary.stderr, "trace decoder warning, see decoder.log")
    slow = invoke([trace, binary, "--slow-turns"])
    (folder / "slow.txt").write_bytes(slow.stdout)
    return analyze(name, folder, mode)


def run_case(build: Path, output: Path, case: str, trial: int, mode: str) -> list[dict]:
    books, inputs, duration = CASES[case]
    results = []
    # Only the warm picture run reuses derived files, which it copies from the
    # cold run. Both runs start in the library.
    with tempfile.TemporaryDirectory() as temporary:
        for name in (["pictures-cold", "pictures-warm"] if case == "pictures" else [case]):
            label = f"{trial:02}-{name}" + ("" if mode == "serial" else f"-{mode}")
            print(f"Running {label}", flush=True)
            folder = output / label
            folder.mkdir()
            card = Path(temporary) / name
            (card / "books").mkdir(parents=True)
            for index, book in enumerate(books):
                shutil.copyfile(ROOT / "corpus" / book, card / "books" / f"{index}.epub")
            if name == "pictures-warm":
                for cache in ("bundles", "pictures", "page-counts"):
                    source = Path(temporary) / "pictures-cold/.biblionaut" / cache
                    if source.exists():
                        shutil.copytree(source, card / ".biblionaut" / cache)
            result = {"run": label, "jobs": mode, "case": name, "books": books, "inputs": inputs, "duration_ms": duration}
            results.append(result)
            try:
                result.update(capture(build, folder, card, name, inputs, duration, mode))
            except (Failure, OSError, ValueError, KeyError, TypeError, IndexError, subprocess.TimeoutExpired) as error:
                result["error"] = str(error)
                print(f"{label} failed: {error}", file=sys.stderr)
                break
    return results


def report(data: dict) -> str:
    lines = ["# Desktop reader workloads", "",
             f"{data['host']} · X4 simulation · 10× panel speed · {data['fonts']} · trace level 3", "",
             "Times are microseconds.",
             "Each row covers one boot and includes startup and idle polls.",
             "The press columns include only presses with a recorded response, including menu actions.",
             "Timings are informational.",
             "See the linked capture directories for the original events.", "",
             "| Run | Boot | Turns | p50 | p95 | p99 | Max | >5 ms | >20 ms | Refresh p50 | Shown p50 | Shown n |",
             "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    navigation = []
    work = ["", "## Work observed", "",
            "The last column gives the biggest exclusive contribution to the longest turn over 5 ms.",
            "An entry of other_us means that the trace did not account for that interval.", "",
            "| Run | Boot | Outcome | Pages | Drawn ahead | Imports | Cache hits | Start (µs) | "
            "Slowest turn contributor (µs) |",
            "| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | --- |"]
    for result in data["runs"]:
        label = result["run"]
        if "error" in result:
            continue
        for boot in result["boots"]:
            start = f"| [{label}]({label}/) | {boot['boot']} |"
            spans = boot["spans"]
            turn = spans["reader/app_turn"]
            metrics = " | ".join(str(turn[key]) for key in
                                 ("count", "p50_us", "p95_us", "p99_us", "max_us", "over_5ms", "over_20ms"))
            refresh = spans.get("reader/press_to_refresh", {})
            shown = spans.get("reader/press_to_shown", {})
            lines.append(f"{start} {metrics} | {refresh.get('p50_us', '—')} | {shown.get('p50_us', '—')} | "
                         f"{shown.get('count', 0)} |")
            if "press_to_shown" in boot:
                times = [" / ".join(map(str, boot[key])) or "none" for key in ("press_to_refresh", "press_to_shown")]
                navigation.append(f"{start} {times[0]} | {times[1]} |")
            top = "— | —"
            if boot["slow_turns"]:
                longest = max(boot["slow_turns"], key=lambda item: item["turn_us"])
                operation, us = max(longest["operations"].items(), key=lambda item: item[1])
                top = f"{longest['start_us']} | {operation} ({us})"
            work.append(f"{start} {result['outcome']} | {len(boot['pages'])} | {boot['drawn_ahead']} | "
                        f"{boot['imports']} | {boot['cache_hits']} | {top} |")
    work.extend(scheduling.table((f"{r['run']} / {b['boot']}", b["scheduling"])
                                 for r in data["runs"] for b in r.get("boots", [])))
    errors = [f"- {r['run']} failed: {r['error']}" for r in data["runs"] if "error" in r]
    if navigation:
        lines.extend(["", "## Within the chapter", "",
                      "Four presses in order (down, down, up, up) after entering the chapter.",
                      "Each column lists recorded responses in press order in microseconds.",
                      "A skipped redraw can leave fewer than four measurements.", "",
                      "| Run | Boot | Press to refresh | Press to shown |", "| --- | ---: | --- | --- |", *navigation])
    if errors:
        work.extend(["", "## Failed runs", "", *errors])
    return "\n".join(lines + work) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools", type=Path, default=ROOT / "build/host-release", help="level 3 desktop build")
    parser.add_argument("--out", type=Path, help="new results folder (default: unique folder in the build)")
    parser.add_argument("--repeat", type=int, default=1, help="number of independent runs of each workload")
    parser.add_argument("--scenario", choices=CASES, action="append", help="run only this scenario (repeatable)")
    parser.add_argument("--jobs", choices=(*scheduling.MODES, "all"), default="serial",
                        help="worker use, or all four modes in rotating order")
    args = parser.parse_args()
    if args.repeat < 1:
        parser.error("--repeat must be positive")
    modes = scheduling.MODES if args.jobs == "all" else (args.jobs,)
    build = args.tools.resolve()
    scenarios = list(dict.fromkeys(args.scenario or CASES))
    fonts = build / "fonts/fonts.bnfn"
    try:
        cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
        expect(re.search(r"^BN_TRACE_LEVEL:\w+=3$", cache, re.M), "configure with -DBN_TRACE_LEVEL=3")
        suffix = ".exe" if os.name == "nt" else ""
        for path in (fonts, build / "app/desktop" / ("biblionaut-desktop" + suffix),
                     build / "tools/trace" / ("bn-trace" + suffix)):
            expect(path.is_file(), f"missing {path}, build biblionaut-desktop bn-trace raster-fonts")
        books = sorted({book for case in scenarios for book in CASES[case][0]})
        fonts_name = re.search(r"^BN_FONTS:\w+=(.+)$", cache, re.M)
        data = {"fonts": fonts_name[1] if fonts_name else fonts.name,
                "host": platform.platform(), "build": str(build), "display_speed": 10, "device": "x4",
                "fonts_sha256": hashlib.sha256(fonts.read_bytes()).hexdigest(),
                "books_sha256": {book: hashlib.sha256((ROOT / "corpus" / book).read_bytes()).hexdigest()
                                 for book in books}, "runs": []}
        if args.out:
            output = args.out.resolve()
            output.mkdir(parents=True)
        else:
            output = Path(tempfile.mkdtemp(prefix="workloads-", dir=build))
        for trial in range(1, args.repeat + 1):
            for case in scenarios:
                offset = (trial - 1) % len(modes)
                for mode in modes[offset:] + modes[:offset]:
                    data["runs"].extend(run_case(build, output, case, trial, mode))
                    (output / "results.json").write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
                    (output / "report.md").write_text(report(data), encoding="utf-8")
        print(output / "report.md")
        return int(any("error" in result for result in data["runs"]))
    except (OSError, Failure) as error:
        print(error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
