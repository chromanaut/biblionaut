"""Summarizes what the shared worker and the application task did in one boot."""

from bisect import bisect_left
from collections import defaultdict

# TracePart numbers, which are part of the trace format.
SOURCES = {2: "import", 3: "picture"}
CLIENTS = {"serial": set(), "picture": {"picture"}, "import": {"import"}, "both": {"picture", "import"}}
MODES = tuple(CLIENTS)

# sd_map is part of sd_open and sd_write_blocks can occur inside several calls.
FILE_CALLS = ("sd_read", "sd_write", "sd_sync", "sd_stat", "sd_open", "sd_close", "sd_make_directory")
OPEN_MODES = {0: "read", 1: "create", 2: "update", 3: "update or create"}


def distribution(values):
    if not values:
        return {"n": 0}
    ordered = sorted(values)
    n = len(ordered)
    return {"n": n, "total": sum(ordered), "max": ordered[-1],
            **{f"p{p}": ordered[(n * p - 1) // 100] for p in (50, 95, 99)}}


def storage_during(windows, storage):
    """Match calls by task and time. Several queued presses can share a call."""
    for task, periods in windows.items():
        calls = storage[task]
        i = 0
        for period in sorted(periods, key=lambda p: p[0]):
            start, end = period[:2]
            while i < len(calls) and calls[i][1] <= start:
                i += 1
            j = i
            while j < len(calls) and calls[j][0] < end:
                j += 1
            yield period, calls[i:j]


def dispatch_storage(presses, storage):
    for (start, end, button), calls in storage_during(presses, storage):
        for begin, finish, name, mode in calls:
            overlap = min(end, finish) - max(start, begin)
            if overlap > 0:
                yield dict(ts=start, button=button, dispatch_us=end - start, call=name, mode=mode,
                           start_us=begin - start, duration_us=finish - begin, overlap_us=overlap)


def summarize(events):
    """Returns the figures for one boot's trace events.

    Keeps the waits for a job's result apart from the job's run time, because the
    two can overlap almost completely.
    """
    batches = defaultdict(lambda: {"local": 0, "queue": [], "run": [], "wait": [], "cancel": [], "steps": 0})
    timings = defaultdict(list)
    gauges = {}
    turns = defaultdict(list)
    syncs = defaultdict(list)
    presses = defaultdict(list)
    pieces = defaultdict(list)
    storage = defaultdict(list)
    # There is one worker, and it has one slot. On the worker's task, each
    # pickup precedes exactly one run, even if the job was canceled. A capture
    # can end during the last run.
    pending = {}
    for event in events:
        name = event["name"]
        if event["ph"] == "C" and name in ("turn_yields", "heap_low_water", "psram_low_water",
                                            "stack_headroom", "job_stack_free", "job_start_failures"):
            gauges[name] = event["args"]["value"]
        cat = event.get("cat")
        if cat == "reader" and name in ("press_to_dispatch", "press_to_refresh", "press_to_shown", "app_turn"):
            timings[name].append(event["dur"])
        if cat == "reader" and name == "press_to_dispatch":
            presses[event["tid"]].append((event["ts"], event["ts"] + event["dur"], event["args"]["button"]))
        if cat == "epub" and name == "import_piece":
            pieces[event["tid"]].append((event["ts"], event["ts"] + event["dur"]))
        if cat == "hw" and name == "sd_map":
            timings[name].append(event["dur"])
        if cat == "hw" and name in FILE_CALLS:
            mode = OPEN_MODES.get(event.get("args", {}).get("mode")) if name == "sd_open" else None
            storage[event["tid"]].append((event["ts"], event["ts"] + event["dur"], name, mode))
            timings[name].append(event["dur"])
            if name == "sd_sync":
                syncs[event["tid"]].append(event["ts"])
        if cat == "reader" and name in ("library_save", "library_titles", "library_title_save", "library_covers"):
            timings[name].append(event["dur"])
        if cat == "reader" and name == "app_turn":
            turns[event["tid"]].append((event["ts"], event["ts"] + event["dur"]))
        if cat == "core" and name in ("slice_deadline", "slice_stop", "slice_limit", "slice_input"):
            timings[name].append(event["dur"])
        if (cat, name) not in (("hw", "job_queue"), ("hw", "job_run"), ("core", "job_wait"),
                               ("core", "job_cancel"), ("core", "job_local")):
            continue
        args = event.get("args", {})
        source = SOURCES.get(args.get("source"), "unknown")
        if name == "job_queue":
            pending[event["tid"]] = source
        if name == "job_run":
            source = pending.pop(event["tid"], "unknown")
            batches[source]["steps"] += args.get("steps", 0)
        if name == "job_local":
            batches[source]["local"] += 1
        else:
            batches[source][name[4:]].append(event["dur"])
    jobs = {key: {k: distribution(v) if isinstance(v, list) else v for k, v in values.items()}
            for key, values in batches.items()}
    for calls in storage.values():
        calls.sort(key=lambda call: call[0])
    for (start, end), calls in storage_during(pieces, storage):
        duration = end - start
        inside = 0
        cursor = start
        for begin, finish, _, _ in calls:
            # Clamp to this step and count overlapping calls only once.
            inside += max(0, min(end, finish) - max(cursor, begin))
            cursor = max(cursor, finish)
        timings["import_piece"].append(duration)
        timings["import_piece_storage"].append(inside)
        timings["import_piece_other"].append(duration - inside)
    # For each turn, count the syncs on the turn's own task that start within
    # it. Do this last, because the trace has a turn after the spans within it.
    counts = []
    for task, periods in turns.items():
        starts = sorted(syncs[task])
        counts.extend(bisect_left(starts, end) - bisect_left(starts, start) for start, end in periods)
    return {"jobs": jobs, "metrics": gauges, "syncs_per_turn": distribution(counts),
            "dispatch_storage": list(dispatch_storage(presses, storage)),
            "timings_us": {k: distribution(v) for k, v in timings.items()}}


def table(samples):
    lines = ["", "## Scheduling", "",
             "Times in microseconds cover the whole captured boot, including setup.",
             "A wait spans the first unsuccessful demand for a result through collection or cancellation.",
             "Waits, queueing and execution overlap. A dash means no observation.", "",
             "| Run | Dispatch p95 | Shown p95 | Deadline stops | Input stops | Step limits | Worker stack free (bytes) |",
             "| --- | ---: | ---: | ---: | ---: | ---: | ---: |"]
    jobs = []
    storage = []
    metadata = []
    waits = []
    pieces = []
    for label, sample in samples:
        times = sample["timings_us"]
        dispatch = times.get("press_to_dispatch", {}).get("p95", "-")
        shown = times.get("press_to_shown", {}).get("p95", "-")
        deadlines = times.get("slice_deadline", {}).get("n", 0)
        inputs = times.get("slice_input", {}).get("n", 0)
        limits = times.get("slice_limit", {}).get("n", 0)
        stack = sample["metrics"].get("job_stack_free", "-")
        lines.append(f"| {label} | {dispatch} | {shown} | {deadlines} | {inputs} | {limits} | {stack} |")
        if "sd_read" in times or "sd_write" in times:
            peaks = [str(times.get(k, {}).get("max", "-")) for k in
                     ("sd_read", "sd_write", "sd_sync", "library_title_save")]
            count = sample.get("syncs_per_turn", {}).get("max", "-")
            storage.append(f"| {label} | " + " | ".join(peaks) + f" | {count} |")
        fields = ("sd_stat", "sd_open", "sd_close", "sd_map")
        if any(k in times for k in fields):
            peaks = [str(times.get(k, {}).get("max", "-")) for k in fields]
            metadata.append(f"| {label} | " + " | ".join(peaks) + " |")
        for row in sample.get("dispatch_storage", []):
            call = row["call"] + (f" ({row['mode']})" if row["mode"] else "")
            waits.append(f"| {label} | {row['ts']} | {row['button']} | {row['dispatch_us']} | "
                         f"{call} | {row['start_us']:+} | {row['overlap_us']} |")
        if "import_piece" in times:
            step = times["import_piece"]
            pieces.append(f"| {label} | {step['n']} | {step['p95']} | {step['total']} | "
                          f"{times['import_piece_storage']['total']} | {times['import_piece_other']['total']} |")
        for source, item in sorted(sample["jobs"].items()):
            queue, run, wait, cancel = (item[k] for k in ("queue", "run", "wait", "cancel"))
            jobs.append(f"| {label} | {source} | {run['n']} | {item['local']} | {queue.get('p95', '-')} | "
                        f"{run.get('p95', '-')} | {wait['n']} | {wait.get('p95', '-')} | "
                        f"{cancel['n']} | {cancel.get('max', '-')} |")
    if jobs:
        lines.extend(["", "| Run | Source | Runs | Local | Queue p95 | Run p95 | Waits | Wait p95 | Cancels | Cancel max |",
                      "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |", *jobs])
    if storage:
        lines.extend(["", "| Run | Read max | Write max | Sync max | Title save max | Most syncs in a turn |",
                      "| --- | ---: | ---: | ---: | ---: | ---: |", *storage])
    if metadata:
        lines.extend(["", "| Run | Stat max | Open max | Close max | Map within open max |",
                      "| --- | ---: | ---: | ---: | ---: |", *metadata])
    if waits:
        lines.extend(["", "Storage calls on the dispatch task while a press waited. Start is relative to the press.", "",
                      "| Run | Press time | Button | Dispatch | Call | Start | Overlap |",
                      "| --- | ---: | ---: | ---: | --- | ---: | ---: |", *waits])
    if pieces:
        lines.extend(["", "Storage counts traced file calls on the task running each import piece.", "",
                      "| Run | Import pieces | Piece p95 | Piece total | In storage | Outside storage |",
                      "| --- | ---: | ---: | ---: | ---: | ---: |", *pieces])
    return lines
