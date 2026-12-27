#!/usr/bin/env python3
"""Run and analyze input scenarios on a dedicated reader test card."""

import argparse
import json
import math
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CASES = ("idle", "forward", "reverse", "burst", "switch", "reflow", "sleep")
NAVIGATION = ("advance", "retreat", "rock", "paced", "boundary", "cover", "follow")
ROM = b"ESP-ROM:"
# The hardware banner names the shared A4 firmware. The test prompt
# distinguishes its two menu layouts before any cache command is sent.
BOARDS = {"x4": "x4", "x3": "x3", "t5": "t5", "papers3": "papers3", "metalio4": "metalio4",
          "a4": "eegoreada4", "a4lite": "eegoreada4"}
C3 = ("x4", "x3")
LEVEL_PANELS = {"t5": "T5", "papers3": "PaperS3"}
PROMPT = b"BN-RESP ready"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def identify(data, device):
    """Check the actual board and test profile before changing test files."""
    require(PROMPT in data, "missing response firmware prompt")
    header = data.split(PROMPT, 1)[0]
    boards = re.findall(rb"Biblionaut [^\r\n]+ \(([^)]+)\)", header)
    require(boards == [BOARDS[device].encode()], "unexpected board")
    if b"BN-RESP device=" not in header:
        require(device == "x4", "missing device profile")
        return dict(device="x4", policy="legacy")
    profiles = re.findall(rb"BN-RESP device=(\w+) wait_us=(\d+) fast_books=([01])(?: fast_chapters=([01]))?\r?\n",
                          header)
    require(len(profiles) == 1 and profiles[0][0] == device.encode(), "unexpected device profile")
    _, wait, fast, chapters = profiles[0]
    policy = {(False, False): "baseline", (True, False): "turns", (False, True): "books", (True, True): "both"}
    profile = dict(device=device, policy=policy[int(wait) > 0, fast == b"1"], turn_wait_us=int(wait),
                   fast_book_selection=fast == b"1")
    # Firmware from before fast chapters does not say, and shows them with a
    # half refresh. No trial has them: only the X4's default does.
    if chapters:
        profile["fast_chapters"] = chapters == b"1"
    if chapters == b"1":
        profile["policy"] = "default"
    return profile


def trial_boot(data, case, device):
    # These readers restart after sleep while USB keeps them powered.
    # Keep the complete raw capture, but decode just the measured boot.
    if device in LEVEL_PANELS and case == "sleep":
        name = LEVEL_PANELS[device]
        marker = f"{name}: still powered after sleep request, restarting".encode()
        data, found, restart = data.partition(marker)
        require(found and restart.lstrip(b"\r\n").startswith(ROM) and restart.count(ROM) == 1
                and b"rst:0xc (RTC_SW_CPU_RST)" in restart and restart.count(b"Biblionaut ") == 1,
                f"missing {name} sleep restart")
    require(data.rfind(ROM) <= 0 and data.count(b"Biblionaut ") == 1, "unexpected device restart")
    return data


def capture(port, folder, case, state, delay, pressure=False, device="x4", layout="normal"):
    """Pulse reset and wait for this boot's prompt before transmitting."""
    with (folder / "raw.bin").open("xb") as raw:
        port.dtr = False
        port.rts = True
        port.dtr = False
        time.sleep(0.2)
        port.reset_input_buffer()
        port.rts = False
        port.dtr = False
        deadline = time.monotonic() + 12
        data = bytearray()
        sent = False
        done = False
        start = 0
        while time.monotonic() < deadline:
            chunk = port.read(max(1, min(32768, port.in_waiting)))
            if not chunk:
                continue
            raw.write(chunk)
            data.extend(chunk)
            if not sent:
                # Windows may reopen the port after the ROM banner.
                start = data.rfind(b"Biblionaut ")
                if start >= 0:
                    banner = data.rfind(ROM, 0, start)
                    if banner >= 0:
                        start = banner
                if start < 0 or PROMPT not in data[start:]:
                    continue
                identify(bytes(data[start:]), device)
                suffix = " pressure" if pressure else "" if layout == "normal" else f" {layout}"
                cmd = f"BN-RESP {state} {case} {delay}{suffix}\n".encode()
                require(port.write(cmd) == len(cmd), "incomplete request")
                sent = True
                limit = deadline = time.monotonic() + 85
            recent = data[max(start, len(data) - len(chunk) - 200):]
            require(b"BN-RESP rejected" not in recent, "test card or request rejected")
            require(b"response: failed" not in recent, "scenario failed on device")
            # Wait for silence after the power path flushes the trace,
            # then verify the final sleep span before resetting.
            if case == "sleep" and (done or b"response: start sleep " in recent):
                done = True
                deadline = min(limit, time.monotonic() + 3)
            elif not done and b"response: done " in recent:
                done = True
                deadline = time.monotonic() + 1
        require(sent, "no response firmware prompt")
        require(done, "no completion marker")
        (folder / "boot.bin").write_bytes(trial_boot(data[start:], case, device))


def decode(tool, folder):
    with (folder / "decoder.log").open("wb") as log:
        for file, options in [("events.txt", ["--out", str(folder / "timeline.json")]),
                              ("memory.txt", ["--memory-summary"]), ("slow.txt", ["--slow-turns"])]:
            with (folder / file).open("wb") as out:
                p = subprocess.run([tool, folder / "boot.bin", *options], stdout=out, stderr=subprocess.PIPE)
            log.write(p.stderr)
            require(p.returncode == 0 and b"warning:" not in p.stderr and b"Boots: 1." in p.stderr, f"check {folder / 'decoder.log'}")
    return json.loads((folder / "timeline.json").read_text(encoding="utf-8"))["traceEvents"]


BUTTONS = {
    "idle": [5], "forward": [5], "reverse": [4], "burst": [5, 5, 4, 4],
    "rock": [5, 4] * 2, "paced": [5, 4] * 2, "cover": [5, 4, 4], "follow": [5, 4, 5],
    "reflow": [1, 5, 1, 5, 2, 0, 0],
}
COVER, TEXT = "1:0+0", "2:0+0"
# Page starts after the first text page, with Noto at 30 px and 8 px margins.
PAGES = {
    "x4": ["2:1+204", "2:5+0", "2:9+49", "2:11+0", "2:14+0", "2:23+0"],
    "x3": ["2:1+261", "2:5+40", "2:10+0", "2:11+0", "2:14+0", "2:25+0"],
    "t5": ["2:1+384", "2:9+0", "2:11+0", "2:14+0", "2:29+0"],
    "a4": ["2:1+277", "2:6+0", "2:11+0", "2:14+0", "2:25+0"],
}
PAGES["papers3"] = PAGES["t5"]
PAGES["metalio4"] = PAGES["x4"]
PAGES["a4lite"] = PAGES["a4"]
COVERS = {"x4": "464x640", "metalio4": "464x640", "x3": "504x696", "t5": "524x723",
          "papers3": "524x723", "a4": "487x672", "a4lite": "487x672"}


def buttons(case, device):
    count = len(PAGES[device])
    if case == "switch":
        # Books follows the optional light controls or vibration setting.
        return [1] + [5] * {"a4": 5, "t5": 5, "metalio4": 4}.get(device, 3) + [1, 5, 1]
    if case == "advance" or case == "boundary":
        return [5] * (count + int(case == "boundary"))
    if case == "retreat":
        return [4] * count
    return BUTTONS[case]


def navigation(events, start, presses):
    # The firmware samples waiting after each turn. A power-off can finish
    # after its end marker, so compare the start of the hardware span.
    waits = []
    opened = None
    for e in events:
        if e.get("ts", 0) < start:
            continue
        if e["name"] == "response: waiting for turn":
            require(opened is None, "duplicate turn wait")
            opened = e["ts"]
        elif e["name"] == "response: turn wait ended":
            require(opened is not None and e["ts"] >= opened, "unmatched turn wait")
            waits.append((opened, e["ts"]))
            opened = None
    require(opened is None, "unfinished turn wait")
    finish = next((e["ts"] for e in events if e["name"].startswith("response: done ")), None)
    require(finish is not None and finish >= presses[-1]["ts"], "missing or early completion")
    spans = [e for e in events if e["ph"] == "X" and start <= e["ts"] < finish]
    offs = [e["ts"] for e in spans if e["name"] == "panel_power_off"]
    refreshes = [e["name"][8:] for e in sorted(spans, key=lambda e: e["ts"])
                 if e["name"] in ("refresh_fast", "refresh_half", "refresh_full")]
    # A foreground import can display an untimed preparation notice before
    # the requested page. Include its panel cost without inventing a press.
    notices = sum("the viewer shows the note" in e["name"] for e in events
                  if start <= e.get("ts", 0) < finish)
    require(len(refreshes) == sum("shown_us" in p for p in presses) + notices, "unmatched navigation refresh")
    return dict(refreshes=refreshes, notices=notices, waits_us=[end - begin for begin, end in waits],
                powered_off=sum(any(begin <= ts <= end for ts in offs) for begin, end in waits),
                gaps_us=[b["ts"] - a["ts"] for a, b in zip(presses, presses[1:])])


def memory_summary(text, device="x4"):
    stats = heap_summary(text, "heap")
    if device not in C3:
        stats["psram"] = heap_summary(text, "psram")
    return stats


def heap_summary(text, name):
    lines = [line for line in text.splitlines() if f" {name} samples=" in line]
    require(len(lines) == 1 and lines[0].startswith("boot=1 "), f"expected one {name} summary")
    stats = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", lines[0])}
    require(stats["samples"] > 0 and stats["restore_failures"] == stats["unpaired"] == 0,
            "missing samples or incomplete memory recovery")
    return stats


def validate_trace(events, short=False):
    for name in ("trace_dropped", "stream_lost"):
        values = [e["args"]["value"] for e in events if e["ph"] == "C" and e["name"] == name]
        require((short or values) and not any(values), f"missing or nonzero {name}")
    require(not any("drops a press" in e["name"] or e["name"] == "response: failed" for e in events),
            "dropped press or firmware failure")


def locations(events):
    pattern = r"book: chapter (\d+) at (\d+\+\d+), \d+ lines?, \d+ glyphs?:"
    return [f"{m[1]}:{m[2]}" for e in events if (m := re.match(pattern, e["name"]))]


def completion(events, case):
    markers = [e["name"] for e in events if e["name"].startswith("response: done ")]
    require(len(markers) == 1, "missing or duplicate completion")
    result = re.fullmatch(r"response: done late_us=(\d+) abandoned=(\d+) size=(\d+) book=(\S+)", markers[0])
    require(result and result[4] == ("01b.epub" if case == "switch" else "01a.epub"), "wrong final book")
    require(int(result[3]) == (26 if case == "reflow" else 30), "wrong text size")
    return dict(late_us=int(result[1]), abandoned=int(result[2]), size=int(result[3]), book=result[4])


def actions(spans):
    # The producer's timestamp and button identify a press even when spans
    # finish out of order, or the viewer combines several pending turns.
    by_press = {}
    for e in spans:
        if e["name"] in ("press_to_dispatch", "press_to_refresh", "press_to_shown"):
            key = e["ts"], e["args"]["button"]
            row = by_press.setdefault(key, dict(ts=key[0], button=key[1]))
            field = e["name"].removeprefix("press_to_") + "_us"
            require(field not in row, "ambiguous press timestamps")
            row[field] = e["dur"]
    rows = []
    for _, row in sorted(by_press.items()):
        require(row.get("dispatch_us", -1) >= 0, "missing dispatch")
        if "refresh_us" in row or "shown_us" in row:
            require(row["dispatch_us"] <= row.get("refresh_us", -1) <= row.get("shown_us", -1),
                    "incomplete or reversed display timing")
            row["prepare_us"] = row["refresh_us"] - row["dispatch_us"]
            row["panel_us"] = row["shown_us"] - row["refresh_us"]
        rows.append(row)
    return rows


def reversal(spans, first, last, device="x4"):
    """Partition the final Up through its shown marker, counting each microsecond once."""
    end = last["ts"] + last["refresh_us"]
    cursor = last["ts"] + last["dispatch_us"]
    shown = first["ts"] + first["shown_us"]
    require(shown <= end, "return refresh before forward page shown")
    times = dict(dispatch_us=last["dispatch_us"], forward_us=max(0, shown - cursor),
                 power_off_us=0, settle_us=0, layout_us=0, draw_us=0, write_us=0,
                 other_us=0, panel_us=last["panel_us"])
    cursor = max(cursor, shown)
    fields = {"viewer_page": "layout_us", "viewer_draw": "draw_us"}
    if device in LEVEL_PANELS:
        # Power-down runs on the refresh task alongside layout and drawing.
        # Only the remainder after the next request delays that refresh.
        wait = sum(e["ts"] + e["dur"] - end for e in spans
                   if e["name"] == "panel_power_off" and e["ts"] <= end < e["ts"] + e["dur"])
        require(wait <= times["panel_us"], "power-down outlasted the return refresh")
        times["power_off_us"] = wait
        times["panel_us"] -= wait
    else:
        fields["panel_power_off"] = "power_off_us"

    def classify(e):
        if e["name"] == "picture_pass":
            return {0: "write_us", 2: "settle_us"}.get(e["args"]["pass"])
        return fields.get(e["name"])

    partition(spans, cursor, end, times, classify)
    return times


def partition(spans, cursor, end, times, classify):
    # Use whole passes, not the SPI writes nested inside them. Spans arrive
    # in completion order. Clip concurrent work to time still unaccounted for.
    for e in sorted(spans, key=lambda e: e["ts"]):
        if e["ts"] >= end:
            break
        field = classify(e)
        stop = min(end, e["ts"] + e["dur"])
        if field and stop > cursor:
            start = max(cursor, e["ts"])
            times["other_us"] += start - cursor
            times[field] += stop - start
            cursor = stop
    times["other_us"] += end - cursor


def book_switch(events, last):
    """Follow the final selection through the new book's first refresh."""
    start = last["ts"] + last["dispatch_us"]
    end = last["ts"] + last["refresh_us"]
    window = [e for e in events if start <= e.get("ts", -1) < end]
    spans = [e for e in window if e["ph"] == "X"]
    # Both foreground imports use viewer_import. The viewer seeks chapter
    # one only after making the bundle and opening the book.
    chapter = min((e["ts"] for e in window if e["name"].startswith("book: chapter 1 has not been imported")),
                  default=end)
    fields = {"viewer_open": "open_us", "viewer_seek": "layout_us", "viewer_page": "layout_us",
              "viewer_load_count": "layout_us", "viewer_draw": "draw_us", "viewer_pictures": "pictures_us"}

    def classify(e):
        if e["name"] == "viewer_import":
            return "bundle_us" if e["ts"] < chapter else "chapter_us"
        if e["name"] == "picture_pass" and e["args"]["pass"] == 0:
            return "write_us"
        return fields.get(e["name"])

    times = dict(dispatch_us=last["dispatch_us"], bundle_us=0, open_us=0, chapter_us=0, layout_us=0,
                 draw_us=0, pictures_us=0, write_us=0, other_us=0, panel_us=last["panel_us"])
    partition(spans, start, end, times, classify)
    # The picture header is checked during preparation. Its rows are read
    # from the card later, while the panel consumes the picture.
    reads = sum(min(end, e["ts"] + e["dur"], p["ts"] + p["dur"]) - e["ts"]
                for p in spans if classify(p) == "write_us"
                for e in spans if e["name"] == "sd_read" and p["ts"] <= e["ts"] < p["ts"] + p["dur"])
    refresh = next((e["name"].removeprefix("refresh_") for e in spans
                    if e["name"].startswith("refresh_") and e["ts"] + e["dur"] >= end), "unknown")
    # The viewer reports an omitted picture after the completed refresh.
    omitted = any(e.get("ts", 0) >= end and e["name"] == "book: of that page, 1 picture not placed"
                  for e in events)
    result = dict(times_us=times, refresh=refresh, write_sd_read_us=reads,
                  source="not placed" if omitted else "unreported")
    for e in window:
        if not e["name"].startswith("book: picture "):
            continue
        if ": from the cache" in e["name"]:
            result["source"] = "cache"
        if ": made from a JPEG" in e["name"]:
            result["source"] = "jpeg"
            result["jpeg_ms"] = {k: int(v) for k, v in re.findall(
                r"(reading|scaling|dithering|caching) ([0-9]+) ms", e["name"])}
    return result


def interruption(events, ts, device="x4"):
    active = [e for e in events if e["ph"] == "X" and e["ts"] <= ts < e["ts"] + e["dur"]
              and e["name"] != "app_turn" and not e["name"].startswith(("press_to_", "hold_to_"))]
    hit = any(e["name"] == "viewer_import_ahead" for e in active)
    operation = min(active, key=lambda e: e["dur"])["name"] if active else None
    later = sorted((e for e in events if e.get("ts", -1) >= ts), key=lambda e: e["ts"])
    paused = any("the import ahead waits" in e["name"] or "pauses its import ahead" in e["name"] for e in later)
    cancel = next((e["ts"] for e in later if "abandons its import ahead" in e["name"]
                   or "abandons the import ahead" in e["name"]), None)
    result = dict(overlap=hit, operation=operation, paused=paused)
    if cancel is not None:
        start = max((e["ts"] for e in events if "imports it ahead" in e["name"] and e["ts"] <= cancel),
                    default=None)
        require(start is not None, "abandonment without a start")
        pieces = [e for e in events if e["name"] == "import_piece" and start <= e["ts"] < cancel]
        slices = [e for e in events if e["name"] == "viewer_import_ahead" and start <= e["ts"] < cancel]
        result.update(cancel_us=cancel - ts, abandoned_slices=len(slices), abandoned_pieces=len(pieces),
                      abandoned_piece_us=sum(e["dur"] for e in pieces))
    restored = next((e["ts"] for e in later if e["name"].startswith("book: memory restored ")
                     and (cancel is None or e["ts"] >= cancel)), None)
    # With PSRAM the importer works beside the pages. Only a release
    # creates a restoration obligation. memory_summary checks each pair.
    if device in C3 and (hit or paused or cancel is not None):
        require(restored is not None, "no memory restoration after interruption")
    if restored is not None and (hit or paused or cancel is not None):
        result["restore_us"] = restored - ts
    return result


def check_sleep(events, start, state, device="x4"):
    require(locations(events) == [COVER, TEXT], "wrong page at sleep")
    require(any(e["name"].startswith("book: its place is saved, chapter 2 at 0+0,") for e in events),
            "position was not saved")
    spans = [e for e in events if e["ph"] == "X" and e["ts"] >= start]
    power = actions(spans)
    holds = [e for e in spans if e["name"] == "hold_to_dispatch"]
    sleeps = [e for e in spans if e["name"] == "press_to_sleep"]
    require(len(power) == len(holds) == len(sleeps) == 1 and power[0]["button"] == holds[0]["args"]["button"] == 6,
            "expected power press, hold and sleep")
    hold, sleep = holds[0], sleeps[0]
    ts = hold["ts"]
    require(power[0]["ts"] < ts == sleep["ts"] and 0 <= hold["dur"] <= sleep["dur"], "wrong sleep timing")
    detail = interruption(events, ts, device)
    require(state != "cold" or "cancel_us" in detail, "sleep did not abandon background import")
    return dict(actions=[dict(ts=ts, button=6, dispatch_us=hold["dur"], sleep_us=sleep["dur"])],
                power_press=power[0], pages=[TEXT], abandoned=int("cancel_us" in detail), **detail)


def check_wake(events, memory, device="x4"):
    # A warm restart can complete before the first periodic counter sample.
    validate_trace(events, short=True)
    require(locations(events) == [TEXT] and sum(e["name"] == "response: wake" for e in events) == 1,
            "did not reopen the saved page")
    require(any(e["name"] == "book: where it was left: chapter 2 at 0+0" for e in events),
            "did not read the saved position")
    page = next(e for e in events if e["name"].startswith("book: chapter 2 at 0+0,"))
    return dict(page_at_us=page["ts"], memory=memory_summary(memory, device), **completion(events, "wake"))


def validate_turns(case, device, presses, after):
    pages = PAGES[device]
    # Faster panels can show a different subset of a burst. Check every
    # shown marker against the position reached by that prefix of inputs.
    paths = {"advance": pages, "boundary": pages + ["3:0+0"], "retreat": pages[-2::-1] + [TEXT],
             "rock": [pages[0], TEXT] * 2, "paced": [pages[0], TEXT] * 2, "cover": [pages[0], TEXT, COVER],
             "follow": [pages[0], TEXT, pages[0]]}
    route = paths[case]
    shown = [i for i, press in enumerate(presses) if "shown_us" in press]
    require(len(presses) == len(route) and shown and after == [route[i] for i in shown] and after[-1] == route[-1],
            f"unexpected page sequence {after} for shown presses {shown}")
    if case == "follow":
        require(shown == [0, 1, 2] and presses[2]["ts"] >= presses[1]["ts"] + presses[1]["shown_us"],
                "missing reversal before follow-up press")
    elif device == "x4":
        expected = {"retreat": [5], "paced": [0, 1]}.get(case, [0, len(presses) - 1])
        require(shown == expected, f"unexpected shown presses {shown}")


def analyze(events, memory, case, state, delay, device="x4"):
    validate_trace(events)
    starts = [e for e in events if e["name"].startswith("response: start ")]
    require(len(starts) == 1 and starts[0]["name"] == f"response: start {case} {state} {delay}",
            "wrong trial marker")
    start = starts[0]["ts"]
    for book in ("01a", "01b") if case == "switch" else ("01a",):
        logs = [e["name"] for e in events if e["name"].startswith(f"book: {book}.epub:")]
        require(logs and any("no bundle yet" in name for name in logs) == (state == "cold"),
                f"unexpected {book} bundle state")
    if case == "sleep":
        return dict(case=case, state=state, delay_us=delay, memory=memory_summary(memory, device),
                    **check_sleep(events, start, state, device))
    before = locations(e for e in events if e.get("ts", 0) < start)
    after = locations(e for e in events if e.get("ts", 0) >= start)
    pages = PAGES[device]
    first = pages[0]
    setup = {"reverse": [first], "retreat": pages}
    require(before == [COVER, TEXT] + setup.get(case, []), f"wrong setup {before}")
    spans = [e for e in events if e["ph"] == "X" and e["ts"] >= start]
    presses = actions(spans)
    require([p["button"] for p in presses] == buttons(case, device), "wrong press sequence")
    if case in NAVIGATION:
        validate_turns(case, device, presses, after)
    else:
        expected = {"idle": [first], "forward": [first], "reverse": [TEXT],
                    "burst": [first, TEXT], "switch": [COVER], "reflow": [TEXT]}
        require(after == expected[case], f"unexpected page sequence {after}")
        require("shown_us" in presses[0] and "shown_us" in presses[-1], "missing opening or final display")
    final = completion(events, case)
    detail = interruption(events, presses[0]["ts"], device)
    if device in C3 and state == "cold" and case in ("reverse", "burst", "switch", "reflow"):
        require("cancel_us" in detail and final["abandoned"] > 0, "expected import cancellation")
    if device not in C3 and state == "cold" and detail["overlap"]:
        require(detail["paused"] or "cancel_us" in detail, "missing importer response to a press")
    if state == "cold" and case == "forward" and (device in C3 or detail["overlap"]):
        require(detail["paused"] and not final["abandoned"], "expected a paused import")
    if case == "cover":
        cover = f"book: picture 1 of 1, {COVERS[device]}: from the cache"
        require(any(e.get("ts", 0) >= start and e["name"].startswith(cover)
                    for e in events), "missing cached cover")
    if case in NAVIGATION:
        detail["navigation"] = navigation(events, start, presses)
    if case == "burst":
        detail["reversal"] = reversal(spans, presses[0], presses[-1], device)
    if case == "switch":
        detail["book_switch"] = book_switch(events, presses[-1])
    if len(presses) > 1:
        if "shown_us" in presses[-1]:
            detail["last_shown_us"] = presses[-1]["shown_us"]
        last = next(p for p in reversed(presses) if "shown_us" in p)
        detail["sequence_us"] = last["ts"] + last["shown_us"] - presses[0]["ts"]
    return dict(case=case, state=state, delay_us=delay, actions=presses, pages=after,
                memory=memory_summary(memory, device), **final, **detail)


def distribution(values):
    ordered = sorted(values)
    return {"n": len(ordered), "max": ordered[-1],
            **{f"p{q}": ordered[math.ceil(len(ordered) * q / 100) - 1] for q in (50, 95, 99)}}


def report(folder, trials):
    groups = {}
    for t in trials:
        key = f"{t['case']} {t['state']}"
        if t["state"] == "cold" and t["case"] not in ("idle", "retreat"):
            key += " overlap" if t["overlap"] else " gap"
        groups.setdefault(key, []).append(t)
    profile = trials[0].get("profile", {"device": "x4", "policy": "legacy"})
    require(all(t.get("profile", profile) == profile for t in trials), "mixed device profiles or refresh policies")
    layout = saved_layout(trials[0])
    require(all(saved_layout(t) == layout for t in trials), "mixed layout policies")
    policy = profile["policy"]
    if layout == "after-frame":
        policy += ", layout after first frame"
    elif layout == "defer-layout":
        policy += ", deferred layout"
    if "turn_wait_us" in profile:
        policy += f" (queued turn wait {profile['turn_wait_us']} us)"
    lines = [f"# {profile['device'].upper()} responsiveness", "", f"Refresh policy: {policy}", "",
             "Opening action and recovery in milliseconds, grouped by actual overlap.",
             "Percentiles use nearest rank. Small samples can put p95 and p99 at the maximum.", "",
             "| Trial | Metric | n | p50 | p95 | p99 | Max |", "|---|---|---:|---:|---:|---:|---:|"]
    stats = {}
    for key, group in sorted(groups.items()):
        stats[key] = {}
        for field in ("dispatch_us", "prepare_us", "refresh_us", "panel_us", "shown_us",
                      "last_shown_us", "sequence_us", "cancel_us", "restore_us", "late_us", "sleep_us", "wake_page_at_us"):
            values = [row[field] for t in group for row in (t["actions"][0], t) if field in row]
            if values:
                d = stats[key][field] = distribution(values)
                nums = " | ".join(f"{d[p] / 1000:.3f}" for p in ("p50", "p95", "p99", "max"))
                lines.append(f"| {key} | {field[:-3]} | {d['n']} | {nums} |")
    lines += ["", "## Individual trials", "",
              "| Capture | Activity | Dispatches | With shown timing | Paused | Abandoned | Pieces | "
              "Min heap | Min largest block | Import allocation failures |",
              "|---|---|---:|---:|---|---:|---:|---:|---:|---:|"]
    for t in trials:
        mem = t["memory"]
        shown = sum("shown_us" in p for p in t["actions"])
        lines.append(f"| {t['path']} | {t['operation'] or '-'} | {len(t['actions'])} | {shown} | "
                     f"{t['paused']} | {t['abandoned']} | {t.get('abandoned_pieces', '-')} | "
                     f"{mem['min_free']} | {mem['min_largest']} | {mem['allocation_failures']} |")
    turns = [t for t in trials if "navigation" in t]
    if turns:
        lines += ["", "## Queued page turns", "",
                  "| Capture | Refreshes | Waits (ms) | Waits ending in power-off | Final press to shown (ms) |",
                  "|---|---|---|---:|---:|"]
        for t in turns:
            nav = t["navigation"]
            waits = ", ".join(f"{v / 1000:.1f}" for v in nav["waits_us"]) or "-"
            last = f"{t['last_shown_us'] / 1000:.3f}" if "last_shown_us" in t else "-"
            lines.append(f"| {t['path']} | {', '.join(nav['refreshes'])} | {waits} | {nav['powered_off']} | "
                         f"{last} |")
    if any("refreshes" in t for t in trials):
        lines += ["", "## Layout during refresh", "",
                  "| Capture | Refresh | Mode | Duration (ms) | First frame ends (ms) | "
                  "Layout through first frame (ms) | Concurrent layout (ms) | Late rows |",
                  "|---|---:|---|---:|---:|---:|---:|---:|"]
        for t in trials:
            for i, r in enumerate(t.get("refreshes", []), 1):
                first = "- | -"
                if "first_frame_us" in r:
                    first = f"{r['first_frame_us'] / 1000:.3f} | {r['early_layout_us'] / 1000:.3f}"
                lines.append(f"| {t['path']} | {i} | {r['mode']} | {r['refresh_us'] / 1000:.3f} | "
                             f"{first} | {r['layout_us'] / 1000:.3f} | {r['late_rows']} |")
    timings = [(t["path"], i, r["timing"]) for t in trials
               for i, r in enumerate(t.get("refreshes", []), 1) if "timing" in r]
    if timings:
        lines += ["", "## Row deadline overruns (us)", "",
                  "Frame and row start at zero. Ties show the first peak.", "",
                  "| Capture | Refresh | Total | Max | 1-2 | 3-10 | >10 | Frame/row | Offset (us) | Layout at peak |",
                  "|---|---:|---:|---:|---:|---:|---:|---|---:|---|"]
        for path, i, timing in timings:
            peak = "- | - | -"
            if timing["max_us"]:
                concurrent = "yes" if timing["max_in_layout"] else "no"
                peak = f"{timing['frame']}/{timing['row']} | {timing['offset_us']} | {concurrent}"
            lines.append(f"| {path} | {i} | {timing['total_us']} | {timing['max_us']} | "
                         f"{timing['rows_1_2']} | {timing['rows_3_10']} | {timing['rows_over_10']} | {peak} |")
    switches = [t for t in trials if "book_switch" in t]
    if switches:
        lines += ["", "## Final book selection to first page (ms)", "",
                  "| Capture | Dispatch | Bundle | Open | Chapter | Layout | Draw | Pictures | Write | Other | "
                  "Panel | Total |", "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
        for t in switches:
            values = " | ".join(f"{us / 1000:.3f}" for us in t["book_switch"]["times_us"].values())
            lines.append(f"| {t['path']} | {values} | {t['last_shown_us'] / 1000:.3f} |")
        lines += ["", "JPEG stages are part of Pictures. SD reads are part of Write.", "",
                  "| Capture | Source | Reading | Scaling | Dithering | Caching | SD reads | Refresh |",
                  "|---|---|---:|---:|---:|---:|---:|---|"]
        for t in switches:
            info = t["book_switch"]
            stages = " | ".join(str(info.get("jpeg_ms", {}).get(k, "-"))
                                for k in ("reading", "scaling", "dithering", "caching"))
            lines.append(f"| {t['path']} | {info['source']} | {stages} | "
                         f"{info['write_sd_read_us'] / 1000:.3f} | {info['refresh']} |")
    bursts = [t for t in trials if "reversal" in t]
    if bursts:
        lines += ["", "## Final Up to return page (ms)", "",
                  "| Capture | Dispatch | Forward left | Power off | Old plane | Layout | Draw | Write | Other | "
                  "Return refresh | Total |", "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
        for t in bursts:
            values = " | ".join(f"{us / 1000:.3f}" for us in t["reversal"].values())
            lines.append(f"| {t['path']} | {values} | {t['last_shown_us'] / 1000:.3f} |")
    if trials and "pressure" in trials[0]:
        lines += ["", "## Workspace under pressure", "",
                  "| Capture | Workspace bytes | Held blocks | Verified EPUBs |", "|---|---:|---:|---:|"]
        for t in trials:
            for part in ("", "wake"):
                if part and part not in t:
                    continue
                row = (t[part] if part else t)["pressure"]
                name = t["path"] + ("/wake" if part else "")
                lines.append(f"| {name} | {row['workspace_bytes']} | {row['held']} | {row['epub_checks']} |")
    (folder / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    (folder / "summary.json").write_text(json.dumps(dict(stats=stats, trials=trials), indent=2) + "\n",
                                         encoding="utf-8")


def plan(cases, delays, state, repeat):
    for i in range(repeat):
        for delay in delays:
            for case in cases:
                for cache in ("cold", "warm") if state == "both" else (state,):
                    yield f"{i + 1}-{delay}-{case}-{cache}", case, cache, delay


def pressure_result(text, memory, case):
    # The allocator prints directly to the serial console. These lines
    # are absent from the JSON timeline, even after a successful retry.
    failed = re.findall(r"heap allocation failed: (\d+) bytes", text)
    require(not failed, f"rejected heap requests in bytes: {failed}")
    require(memory["allocation_failures"] == 0, "importer allocation failed")
    require("no memory" not in text, "reader reported insufficient memory")
    match = re.search(r"response: workspace bytes=([1-9]\d*) held=24\b", text)
    require(match, "missing workspace reservation or pressure")
    checks = text.count("book: verified EPUB directory")
    require(checks >= (2 if case == "switch" else 1), "missing EPUB directory verification")
    refusals = re.findall(r"map_pool_refused=(\d+)", text)
    require(not any(map(int, refusals)), "flash mapping pool refused a request")
    require(refusals or case == "wake", "missing flash mapping pool sample")
    return dict(workspace_bytes=int(match[1]), epub_checks=checks, held=24)


def pressure_check(folder, trial, case):
    text = (folder / "events.txt").read_text(encoding="utf-8", errors="replace")
    trial["pressure"] = pressure_result(text, trial["memory"], case)


ROW_TIMING = {
    "panel_late_us": ("total_us", "us"),
    "panel_max_late_us": ("max_us", "us"),
    "panel_late_frame": ("frame", "frame"),
    "panel_late_row": ("row", "row"),
    "panel_late_at": ("offset_us", "offset_us"),
    "panel_over_2us": ("over_2", "rows"),
    "panel_over_10us": ("over_10", "rows"),
}


def row_timing(fields, count, refresh, layout):
    require(len(fields) == len(ROW_TIMING), "incomplete row timing")
    peak = fields["max_us"]
    total = fields["total_us"]
    offset = fields["offset_us"]
    small = count - fields["over_2"]
    medium = fields["over_2"] - fields["over_10"]
    large = fields["over_10"]
    require(min(small, medium, large) >= 0, "invalid late-row counts")
    require((count == 0) == (peak == 0) and (peak > 2) == (medium + large > 0)
            and (peak > 10) == (large > 0), "inconsistent peak lateness")
    # One row in the highest occupied range must reach the reported peak.
    minimum = small + 3 * medium + 11 * large
    if count:
        minimum += peak - (11 if large else 3 if medium else 1)
    maximum = min(2, peak) * small + min(10, peak) * medium + peak * large
    require(minimum <= total <= maximum and total <= refresh["dur"], "invalid total lateness")
    require(peak <= offset <= refresh["dur"], "peak outside refresh")
    require(count or not any(fields.values()), "unexpected peak for on-time refresh")
    at = refresh["ts"] + offset
    concurrent = bool(count) and any(step["ts"] <= at < step["ts"] + step["dur"] for step in layout)
    return dict(total_us=total, max_us=peak, rows_1_2=small, rows_3_10=medium, rows_over_10=large,
                frame=fields["frame"], row=fields["row"], offset_us=offset, max_in_layout=concurrent)


def saved_layout(saved):
    # Older plans used a boolean and the first X4 captures were just lists.
    if isinstance(saved, list):
        return "normal"
    return saved.get("layout", "defer-layout" if saved.get("defer_layout") else "normal")


def recorded_layout(events):
    names = {e["name"] for e in events}
    after = "response: layout after frame" in names
    deferred = "response: layout deferred" in names
    require(not (after and deferred), "mixed layout markers")
    return "after-frame" if after else "defer-layout" if deferred else "normal"


def layout_overlap(layout, begin, end):
    return sum(max(0, min(end, step["ts"] + step["dur"]) - max(begin, step["ts"])) for step in layout)


def refresh_samples(events, start, policy="normal"):
    """Match each level-panel refresh with its late rows and concurrent layout."""
    measured = sorted((e for e in events if e.get("ts", -1) >= start), key=lambda e: e["ts"])
    layout = [e for e in events if e["name"] == "viewer_layout_ahead" and e["ph"] == "X"]
    samples = []
    pending = None
    fields = {}
    first = None
    for e in measured:
        if e["name"] in ("refresh_fast", "refresh_half", "refresh_full") and e["ph"] == "X":
            require(pending is None, "missing late-row count")
            pending = e
        elif e["name"] == "panel_first_frame":
            require(pending is not None and e["ts"] >= pending["ts"] + pending["dur"] and first is None,
                    "unmatched first frame")
            first = e.get("args", {}).get("offset_us")
            require(isinstance(first, int) and 0 < first <= pending["dur"], "invalid first frame")
        elif e["name"] in ROW_TIMING:
            require(pending is not None and e["ts"] >= pending["ts"] + pending["dur"], "unmatched row timing")
            key, arg = ROW_TIMING[e["name"]]
            value = e.get("args", {}).get(arg)
            require(key not in fields and isinstance(value, int) and value >= 0, "invalid or duplicate row timing")
            fields[key] = value
        elif e["name"] == "panel_late_rows":
            require(pending is not None, "unmatched late-row count")
            begin = pending["ts"]
            end = begin + pending["dur"]
            require(e["ts"] >= end, "late-row count before refresh finished")
            sample = dict(mode=pending["name"][8:], refresh_us=pending["dur"],
                          layout_us=layout_overlap(layout, begin, end), late_rows=e["args"]["rows"])
            if first is not None:
                sample["first_frame_us"] = first
                sample["early_layout_us"] = layout_overlap(layout, begin, begin + first)
                first = None
            if fields:  # Older firmware reports only the count.
                sample["timing"] = row_timing(fields, sample["late_rows"], pending, layout)
                fields = {}
            samples.append(sample)
            pending = None
    require(pending is None and samples, "missing refresh or late-row count")
    require(all(("timing" in sample) == ("timing" in samples[0]) for sample in samples), "missing row timing")
    if policy == "after-frame" or any("first_frame_us" in r for r in samples):
        require(all("first_frame_us" in r for r in samples), "missing first frame")
    if policy == "after-frame":
        require(not any(r["early_layout_us"] for r in samples), "layout ran before first frame finished")
    if policy == "defer-layout":
        require(not any(r["layout_us"] for r in samples), "layout ran during a deferred refresh")
    return samples


def check(tool, folder, case, state, delay, device="x4"):
    profile = identify((folder / "boot.bin").read_bytes(), device)
    events = decode(tool, folder)
    memory = (folder / "memory.txt").read_text(encoding="utf-8")
    layout = recorded_layout(events)
    trial = dict(profile=profile, layout=layout, defer_layout=layout == "defer-layout",
                 **analyze(events, memory, case, state, delay, device))
    if device in LEVEL_PANELS:
        start = next(e["ts"] for e in events if e["name"].startswith("response: start "))
        trial["refreshes"] = refresh_samples(events, start, layout)
    return trial


def read_plan(saved):
    if isinstance(saved, list):
        return "x4", False, saved
    require(isinstance(saved, dict) and isinstance(saved.get("pressure"), bool), "unknown capture plan")
    device = saved.get("device", "x4")
    require(device in BOARDS and ("device" in saved or saved["pressure"]), "unknown device profile")
    require(not saved["pressure"] or device in C3, "pressure requires a C3 reader")
    return device, saved["pressure"], saved["jobs"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    run = sub.add_parser("run", help="reset the reader and run scenarios on a dedicated test card")
    run.add_argument("port")
    run.add_argument("--device", choices=BOARDS, default="x4")
    run.add_argument("--out", type=Path, required=True)
    run.add_argument("--case", choices=CASES + NAVIGATION, nargs="+", default=CASES)
    run.add_argument("--state", choices=("cold", "warm", "both"), default="both")
    run.add_argument("--delay-us", type=int, nargs="+", default=[50000, 120000, 200000])
    run.add_argument("--repeat", type=int, default=1)
    layout_options = run.add_mutually_exclusive_group()
    layout_options.add_argument("--defer-layout", dest="layout", action="store_const", const="defer-layout",
                                help="defer speculative layout until refresh ends")
    layout_options.add_argument("--after-frame", dest="layout", action="store_const", const="after-frame",
                                help="defer speculative layout until the first frame ends")
    run.set_defaults(layout="normal")
    run.add_argument("--pressure", action="store_true", help="hold small allocations and check workspace use")
    replay = sub.add_parser("check", help="re-decode a saved run without a reader")
    replay.add_argument("out", type=Path)
    for p in (run, replay):
        p.add_argument("--decoder", type=Path, default=ROOT / "build/host-release/tools/trace" /
                       ("bn-trace.exe" if os.name == "nt" else "bn-trace"))
    args = parser.parse_args()
    require(args.decoder.is_file(), f"build bn-trace first or specify --decoder ({args.decoder})")
    manifest = args.out / "plan.json"
    if args.mode == "run":
        device = args.device
        require(not args.pressure or device in C3, "pressure requires a C3 reader")
        require(args.layout == "normal" or device in LEVEL_PANELS, "deferred layout requires a level panel")
        import serial
        require(args.repeat > 0 and all(0 <= d <= 250000 for d in args.delay_us), "invalid repeat or delay")
        jobs = list(plan(args.case, args.delay_us, args.state, args.repeat))
        require(len({j[0] for j in jobs}) == len(jobs), "use --repeat for duplicate cases or delays")
        args.out.mkdir(parents=True)
        pressure = args.pressure
        saved = dict(device=device, pressure=pressure, jobs=jobs, layout=args.layout)
        manifest.write_text(json.dumps(saved, indent=2) + "\n", encoding="utf-8")
    else:
        saved = json.loads(manifest.read_text(encoding="utf-8"))
        # A list, or an object containing only pressure and jobs, predates
        # device profiles and was always recorded on an X4.
        device, pressure, jobs = read_plan(saved)
        require(jobs and len({j[0] for j in jobs}) == len(jobs), "empty or duplicate capture plan")
    layout = saved_layout(saved)
    require(layout == "normal" or (device in LEVEL_PANELS and layout in ("after-frame", "defer-layout")),
            "invalid layout policy")
    trials = []
    for name, case, state, delay in jobs:
        require(re.fullmatch(r"[\w-]+", name), "invalid capture name")
        folder = args.out / name
        print(folder, flush=True)
        if args.mode == "run":
            folder.mkdir()
            with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=2) as port:
                capture(port, folder, case, state, delay, pressure, device, layout)
        trial = dict(path=name, **check(args.decoder, folder, case, state, delay, device))
        require(trial["layout"] == layout, "unexpected layout policy")
        if pressure:
            pressure_check(folder, trial, case)
        if case == "sleep":
            wake = folder / "wake"
            if args.mode == "run":
                wake.mkdir()
                with serial.Serial(args.port, 115200, timeout=0.05, write_timeout=2) as port:
                    capture(port, wake, "wake", "warm", 0, pressure, device, layout)
            require(identify((wake / "boot.bin").read_bytes(), device) == trial["profile"], "wake profile changed")
            events = decode(args.decoder, wake)
            require(recorded_layout(events) == layout,
                    "wake layout policy changed")
            trial["wake"] = check_wake(events, (wake / "memory.txt").read_text(encoding="utf-8"), device)
            if pressure:
                pressure_check(wake, trial["wake"], "wake")
            trial["wake_page_at_us"] = trial["wake"]["page_at_us"]
        trials.append(trial)
    report(args.out, trials)
    print(f"{len(trials)} trials passed. See {args.out / 'report.md'}")


if __name__ == "__main__":
    try:
        main()
    except (ImportError, KeyError, OSError, ValueError) as error:
        sys.exit(str(error))
