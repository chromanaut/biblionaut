"""Summarizes what the shared worker and the application task did in one boot."""

from bisect import bisect_left
from collections import defaultdict

# TracePart numbers, which are part of the trace format.
SOURCES = {2: "import", 3: "picture"}
CLIENTS = {"serial": set(), "picture": {"picture"}, "import": {"import"}, "both": {"picture", "import"}}
MODES = tuple(CLIENTS)


def distribution(values):
    if not values:
        return {"n": 0}
    ordered = sorted(values)
    n = len(ordered)
    return {"n": n, "total": sum(ordered), "max": ordered[-1],
            **{f"p{p}": ordered[(n * p - 1) // 100] for p in (50, 95, 99)}}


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
        if cat == "hw" and name in ("sd_read", "sd_write", "sd_sync"):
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
    # For each turn, count the syncs on the turn's own task that start within
    # it. Do this last, because the trace has a turn after the spans within it.
    counts = []
    for task, periods in turns.items():
        starts = sorted(syncs[task])
        counts.extend(bisect_left(starts, end) - bisect_left(starts, start) for start, end in periods)
    return {"jobs": jobs, "metrics": gauges, "syncs_per_turn": distribution(counts),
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
    return lines
