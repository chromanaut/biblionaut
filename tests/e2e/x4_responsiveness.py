"""Tests tools/x4-responsiveness.py offline, without pyserial or an attached
device.
"""

import json
import runpy
import tempfile
import unittest
from pathlib import Path

suite = runpy.run_path(str(Path(__file__).resolve().parents[2] / "tools/x4-responsiveness.py"))
HEAP = ("boot=1 heap samples=4 min_free=20000 min_largest=12000 low=11000 restored=1 "
        "allocation_failures=1 restore_failures=0 unpaired=0")


def log(ts, name):
    return dict(ph="i", ts=ts, name=name)


def span(ts, name, dur, button=5):
    return dict(ph="X", ts=ts, name=name, dur=dur, args=dict(button=button))


def trial():
    return [
        dict(ph="C", name="trace_dropped", args=dict(value=0)),
        dict(ph="C", name="stream_lost", args=dict(value=0)),
        log(1, "book: 01a.epub: no bundle yet"),
        log(2, "book: chapter 1 at 0+0, 1 line, 2 glyphs:"),
        span(3, "press_to_dispatch", 1),
        log(4, "book: chapter 2 at 0+0, 12 lines, 249 glyphs:"),
        log(5, "book: chapter 3 has not been imported: the viewer imports it ahead"),
        log(6, "response: start forward cold 5"),
        span(7, "viewer_import_ahead", 12),
        span(10, "sd_read", 6),
        span(11, "press_to_dispatch", 9),
        log(21, "book: Down shows the page written ahead, and the import ahead waits"),
        span(11, "press_to_refresh", 15),
        span(11, "press_to_shown", 60),
        log(80, "book: chapter 2 at 1+204, 14 lines, 285 glyphs:"),
        log(90, "book: memory restored heap free=100"),
        log(91, "response: done late_us=2 abandoned=0 size=30 book=01a.epub"),
    ]


def analyze(events):
    return suite["analyze"](events, HEAP, "forward", "cold", 5)


class Responsiveness(unittest.TestCase):
    def test_jobs_and_books_menu(self):
        identify = suite["identify"]
        header = (b"Biblionaut test (t5)\nBN-RESP device=t5 wait_us=0 fast_books=0\n"
                  b"BN-RESP jobs=both\nBN-RESP ready\n")
        self.assertEqual(identify(header, "t5")["jobs"], "both")
        for bad in (b"bogus", b"both\nBN-RESP jobs=serial"):
            with self.assertRaises(ValueError):
                identify(header.replace(b"both", bad), "t5")
        with self.assertRaises(ValueError):
            identify(header.replace(b"t5", b"x4"), "x4")
        self.assertEqual(suite["buttons"]("switch", "t5", [log(1, "response: books up=2")]),
                         [1, 4, 4, 1, 5, 1])
        with self.assertRaises(ValueError):
            suite["buttons"]("switch", "t5", [log(1, "response: books up=0")])

    def test_job_trials_need_worker_headroom_even_without_an_eligible_batch(self):
        sample = suite["scheduling_sample"]
        stack = dict(ph="C", name="job_stack_free", args=dict(value=3200))
        failed = dict(ph="C", name="job_start_failures", args=dict(value=1))
        batch = dict(ph="X", name="job_queue", cat="hw", tid=2, dur=3, args=dict(source=2))
        self.assertFalse(sample({}, [])["jobs"])
        self.assertFalse(sample(dict(jobs="serial"), [])["jobs"])
        self.assertFalse(sample(dict(jobs="picture"), [stack])["jobs"])
        self.assertIn("import", sample(dict(jobs="both"), [stack, batch])["jobs"])
        for events in ([], [stack, failed], [stack, batch], [dict(stack, args=dict(value=0))]):
            with self.assertRaises(ValueError):
                sample(dict(jobs="picture"), events)

    def test_device_and_policy_are_checked_before_sending_commands(self):
        identify = suite["identify"]
        old = b"Biblionaut test (x4)\r\nBN-RESP ready\n"
        self.assertEqual(identify(old, "x4")["policy"], "legacy")
        for device, board in suite["BOARDS"].items():
            header = (f"ESP-ROM:esp32s3\nBiblionaut test ({board})\r\n"
                      f"BN-RESP device={device} wait_us=200000 fast_books=1\r\nBN-RESP ready\n").encode()
            self.assertEqual(identify(header, device), dict(device=device, policy="both", turn_wait_us=200000,
                                                            fast_book_selection=True))
            for says, policy in ((b"0", "both"), (b"1", "default")):
                self.assertEqual(identify(header.replace(b"books=1", b"books=1 fast_chapters=" + says), device),
                                 dict(device=device, policy=policy, turn_wait_us=200000, fast_book_selection=True,
                                      fast_chapters=says == b"1"))
            with self.assertRaises(ValueError):
                identify(header, "a4" if device != "a4" else "a4lite")
        with self.assertRaises(ValueError):
            identify(old.replace(b"x4", b"x3"), "x3")
        with self.assertRaises(ValueError):
            identify(old.replace(b"BN-RESP ready", b"BN-RESP device=x4 bad\nBN-RESP ready"), "x4")

    def test_psram_import_can_pause_without_returning_page_memory(self):
        events = [e for e in trial() if not e["name"].startswith("book: memory")]
        for e in events:
            if "the import ahead waits" in e["name"]:
                e["name"] = "book: chapter 3: a press pauses its import ahead"
            e["name"] = e["name"].replace("1+204", "1+277")
        memory = HEAP + "\n" + HEAP.replace("heap", "psram").replace("restored=1", "restored=0")
        result = suite["analyze"](events, memory, "forward", "cold", 5, "a4")
        self.assertTrue(result["paused"] and result["overlap"])
        self.assertNotIn("restore_us", result)
        self.assertEqual(result["memory"]["psram"]["restored"], 0)
        with self.assertRaises(ValueError):
            suite["analyze"](events, memory, "forward", "cold", 5, "x3")
        with self.assertRaises(ValueError):
            suite["memory_summary"](memory.replace("unpaired=0", "unpaired=1"), "metalio4")
        with self.assertRaises(ValueError):
            suite["memory_summary"](HEAP, "a4lite")

    def test_press_after_commit_keeps_its_timing_without_claiming_an_interruption(self):
        events = [dict(e, name=e["name"].replace("1+204", "1+384")) for e in trial()
                  if "the import ahead waits" not in e["name"] and "memory restored" not in e["name"]]
        memory = HEAP + "\n" + HEAP.replace("heap", "psram")

        def replay(*extra):
            return suite["analyze"](events + list(extra), memory, "forward", "cold", 5, "t5")

        done = "book: chapter 3 imported in 123 ms: whole, 27 blocks"
        # A span arrives after its children. Use timestamps, not record order.
        row = replay(log(9, done))
        self.assertFalse(row["paused"] or row["overlap"])
        self.assertEqual(row["completed_chapter"], 3)
        self.assertEqual(row["operation"], "sd_read")
        self.assertEqual(row["actions"][0]["dispatch_us"], 9)
        with tempfile.TemporaryDirectory() as tmp:
            suite["report"](Path(tmp), [dict(row, path="after")])
            groups = json.loads((Path(tmp) / "summary.json").read_text())["stats"]
            self.assertEqual(set(groups), {"forward cold after import"})

        retry = log(10, "book: chapter 3 has not been imported: the viewer imports it ahead")
        for extra in ([], [log(9, done.replace("chapter 3", "chapter 2"))],
                      [log(9, done.replace("whole", "refused"))], [log(4, done)], [log(12, done)],
                      [log(9, done), retry]):
            with self.subTest(events=extra), self.assertRaisesRegex(ValueError, "missing importer response"):
                replay(*extra)

    def test_sleep_accepts_one_announced_software_restart_on_the_expected_device(self):
        boot = suite["trial_boot"]
        first = b"ESP-ROM:esp32s3\nBiblionaut test (t5)\n"
        message = b"T5: still powered after sleep request, restarting\r\n"
        restart = b"ESP-ROM:esp32s3\nrst:0xc (RTC_SW_CPU_RST)\nBiblionaut test (t5)\n"
        raw = first + message + restart
        self.assertEqual(boot(raw, "sleep", "t5"), first)
        paper = raw.replace(b"t5", b"papers3").replace(b"T5:", b"PaperS3:")
        self.assertEqual(boot(paper, "sleep", "papers3"), first.replace(b"t5", b"papers3"))
        with self.assertRaises(ValueError):
            boot(paper.replace(b"PaperS3:", b"T5:"), "sleep", "papers3")
        for data in (first, first + restart, first + first + message + restart, raw + restart,
                     raw.replace(b"RTC_SW_CPU_RST", b"RTCWDT_RTC_RST")):
            with self.assertRaises(ValueError):
                boot(data, "sleep", "t5")
        with self.assertRaises(ValueError):
            boot(raw, "idle", "t5")
        with self.assertRaises(ValueError):
            boot(raw, "sleep", "x4")

    def test_s31_uses_four_text_pages_and_needs_a_key_to_wake(self):
        device = "metalio4plus"
        self.assertNotIn("sleep", suite["trial_cases"](device, None))
        self.assertIn("sleep", suite["trial_cases"]("t5", None))
        with self.assertRaises(ValueError):
            suite["trial_cases"](device, ["forward", "sleep"])
        self.assertEqual(suite["buttons"]("boundary", device), [5] * 4)
        self.assertEqual(suite["buttons"]("retreat", device), [4] * 3)
        shown = {"shown_us": 5}
        suite["validate_turns"]("boundary", device, [shown, {}, {}, shown], ["2:7+0", "3:0+0"])
        self.assertEqual(suite["COVERS"][device], "667x921")

    def test_fixture_offsets_and_menu_rows_follow_device(self):
        buttons = suite["buttons"]
        for device, steps, rows in (("x4", 6, 3), ("x3", 6, 3), ("t5", 5, 5), ("papers3", 5, 3),
                                    ("a4", 5, 5), ("a4lite", 5, 3), ("metalio4", 6, 4)):
            self.assertEqual(buttons("advance", device), [5] * steps)
            self.assertEqual(buttons("boundary", device), [5] * (steps + 1))
            self.assertEqual(buttons("retreat", device), [4] * steps)
            self.assertEqual(buttons("switch", device), [1] + [5] * rows + [1, 5, 1])
        turns = suite["validate_turns"]
        shown = {"shown_us": 5}
        turns("boundary", "a4lite", [shown, {}, {}, {}, {}, shown], ["2:1+277", "3:0+0"])
        for device in ("t5", "papers3"):
            turns("advance", device, [shown, {}, {}, {}, shown], ["2:1+384", "2:29+0"])
            self.assertEqual(suite["COVERS"][device], "524x723")
        turns("paced", "x3", [shown] * 4, ["2:1+261", "2:0+0"] * 2)
        turns("retreat", "a4", [shown, {}, {}, {}, shown], ["2:14+0", "2:0+0"])
        with self.assertRaises(ValueError):
            turns("boundary", "a4", [shown, {}, {}, {}, {}, shown], ["2:1+204", "3:0+0"])

    def test_replay_keeps_old_x4_plans_and_rejects_mixed_trials(self):
        plan = suite["read_plan"]
        self.assertEqual(plan([]), ("x4", False, []))
        self.assertEqual(plan(dict(pressure=True, jobs=[])), ("x4", True, []))
        self.assertEqual(plan(dict(device="a4", pressure=False, jobs=[])), ("a4", False, []))
        with self.assertRaises(ValueError):
            plan(dict(device="a4", pressure=True, jobs=[]))
        rows = [dict(analyze(trial()), profile=dict(device="x4", policy=p)) for p in ("baseline", "both")]
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(ValueError):
            suite["report"](Path(tmp), rows)

    def test_distinguishes_dispatch_from_drawing_and_panel(self):
        result = analyze(trial())
        self.assertTrue(result["paused"] and result["overlap"])
        self.assertEqual(result["operation"], "sd_read")
        self.assertEqual(result["restore_us"], 79)
        self.assertEqual(result["actions"], [dict(ts=11, button=5, dispatch_us=9, prepare_us=6,
                                                  refresh_us=15, shown_us=60, panel_us=45)])

    def test_rejects_missing_or_corrupt_evidence(self):
        for name in ("press_to_refresh", "press_to_shown", "press_to_dispatch", "book: memory",
                     "response: done", "response: start", "book: chapter 2 at 1", "stream_lost"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                analyze([e for e in trial() if not e["name"].startswith(name)])
        for event in [span(11, "press_to_dispatch", 1), span(22, "press_to_shown", 1),
                      log(30, "book: the viewer drops a press"), dict(ph="C", name="trace_dropped", args=dict(value=1))]:
            with self.assertRaises(ValueError):
                analyze(trial() + [event])
        for field in ("unpaired", "restore_failures"):
            with self.assertRaises(ValueError):
                suite["memory_summary"](HEAP.replace(field + "=0", field + "=1"))

    def test_missing_middle_redraws_keep_their_dispatch(self):
        rows = suite["actions"]([span(1, "press_to_dispatch", 2), span(3, "press_to_dispatch", 1),
                                 span(1, "press_to_shown", 10), span(1, "press_to_refresh", 5)])
        self.assertEqual(rows[1], dict(ts=3, button=5, dispatch_us=1))

    def test_burst_partitions_the_final_press_without_counting_overlapping_work_twice(self):
        setup = trial()[:6]
        setup[2] = log(1, "book: 01a.epub: opens its bundle")
        events = setup + [
            log(6, "response: start burst warm 5"),
            span(10, "press_to_dispatch", 1), span(20, "press_to_dispatch", 1),
            span(30, "press_to_dispatch", 1, 4), span(40, "press_to_dispatch", 2, 4),
            span(10, "press_to_refresh", 2), span(10, "press_to_shown", 60),
            span(70, "panel_power_off", 12), span(60, "viewer_page", 15),
            dict(span(82, "picture_pass", 8), args={"pass": 2}),
            log(91, "book: chapter 2 at 1+204, 14 lines, 285 glyphs:"),
            span(92, "viewer_page", 4), span(96, "viewer_draw", 4),
            span(102, "panel_write", 4), dict(span(100, "picture_pass", 12), args={"pass": 0}),
            span(40, "press_to_refresh", 70, 4), span(40, "press_to_shown", 120, 4),
            log(161, "book: chapter 2 at 0+0, 12 lines, 249 glyphs:"), trial()[-1],
        ]
        result = suite["analyze"](events, HEAP, "burst", "warm", 5)
        self.assertEqual(result["reversal"], dict(dispatch_us=2, forward_us=28, power_off_us=7,
                                                  settle_us=8, layout_us=9, draw_us=4, write_us=10,
                                                  other_us=2, panel_us=50))
        self.assertEqual(sum(result["reversal"].values()), result["last_shown_us"])
        with tempfile.TemporaryDirectory() as tmp:
            suite["report"](Path(tmp), [dict(path="burst", **result)])
            self.assertIn("Final Up", (Path(tmp) / "report.md").read_text())
        # On a continued turn, the old plane already holds the forward page.
        times = suite["reversal"]([], result["actions"][0], result["actions"][-1])
        self.assertEqual(times["power_off_us"] + times["settle_us"], 0)
        self.assertEqual(sum(times.values()), 120)

    def test_level_panel_power_down_overlaps_preparation_and_can_delay_the_refresh(self):
        first = dict(ts=0, shown_us=20)
        last = dict(ts=10, dispatch_us=2, refresh_us=50, panel_us=100)
        for duration, wait in ((30, 0), (65, 25)):
            spans = [span(20, "viewer_page", 12), span(20, "panel_power_off", duration),
                     span(32, "viewer_draw", 28)]
            for device in ("t5", "papers3"):
                times = suite["reversal"](spans, first, last, device)
                self.assertEqual(times["power_off_us"], wait)
                self.assertEqual(times["panel_us"], 100 - wait)
                self.assertEqual(times["layout_us"] + times["draw_us"], 40)
                self.assertEqual(sum(times.values()), 150)

    def test_switch_splits_imports_and_keeps_nested_sd_reads_out_of_total(self):
        last = dict(ts=10, dispatch_us=2, refresh_us=70, shown_us=110, panel_us=40)
        events = [log(9, "book: picture 1: from the cache"), span(12, "viewer_import", 8),
                  span(20, "viewer_open", 5), span(25, "viewer_seek", 3),
                  log(26, "book: chapter 1 has not been imported"), span(28, "viewer_import", 8),
                  span(38, "viewer_draw", 4), span(42, "viewer_pictures", 15),
                  log(55, "book: picture 2: made from a JPEG, reading 3 ms, caching 5 ms"),
                  span(62, "sd_read", 7), dict(span(58, "picture_pass", 21), args={"pass": 0}),
                  span(79, "refresh_half", 40)]
        info = suite["book_switch"](events, last)
        self.assertEqual(info["times_us"], dict(dispatch_us=2, bundle_us=8, open_us=5, chapter_us=8,
                                               layout_us=3, draw_us=4, pictures_us=15, write_us=21,
                                               other_us=4, panel_us=40))
        self.assertEqual(sum(info["times_us"].values()), last["shown_us"])
        self.assertEqual(info["write_sd_read_us"], 7)
        self.assertEqual(info["refresh"], "half")
        self.assertEqual(info["jpeg_ms"], dict(reading=3, caching=5))
        self.assertEqual(info["source"], "jpeg")
        self.assertEqual(suite["book_switch"](events[:1], last)["source"], "unreported")
        cached = suite["book_switch"]([log(30, "book: picture 2: from the cache")], last)
        self.assertEqual(cached["source"], "cache")
        self.assertEqual(cached["times_us"]["bundle_us"], 0)
        skipped = suite["book_switch"]([log(130, "book: of that page, 1 picture not placed")], last)
        self.assertEqual(skipped["source"], "not placed")

    def test_follow_requires_the_return_page_before_the_final_down(self):
        validate = suite["validate_turns"]
        taps = [dict(ts=10, shown_us=30), dict(ts=20, shown_us=60), dict(ts=110, shown_us=40)]
        pages = ["2:1+384", "2:0+0", "2:1+384"]
        self.assertEqual(suite["buttons"]("follow", "papers3"), [5, 4, 5])
        validate("follow", "papers3", taps, pages)
        taps[2]["ts"] = 79
        with self.assertRaises(ValueError):
            validate("follow", "papers3", taps, pages)

    def test_refresh_samples_clip_layout_steps_and_require_a_count_per_refresh(self):
        sample = suite["refresh_samples"]
        count = dict(log(31, "panel_late_rows"), args=dict(rows=7))
        refresh = span(10, "refresh_fast", 20)
        events = [log(1, "panel_late_rows"), span(5, "viewer_layout_ahead", 8),
                  span(18, "viewer_layout_ahead", 4), count, refresh, span(27, "viewer_layout_ahead", 9)]
        self.assertEqual(sample(events, 8), [dict(mode="fast", refresh_us=20, layout_us=10, late_rows=7)])
        for bad in ([refresh], [count], [refresh, count, count], [refresh, dict(count, ts=28)]):
            with self.assertRaises(ValueError):
                sample(bad, 8)

    def test_row_timing_uses_the_first_peak_and_half_open_layout_spans(self):
        sample = suite["refresh_samples"]
        refresh = span(10, "refresh_fast", 100)
        values = [("late_us", "us", 18), ("max_late_us", "us", 12), ("late_frame", "frame", 2),
                  ("late_row", "row", 31), ("late_at", "offset_us", 40), ("over_2us", "rows", 2),
                  ("over_10us", "rows", 1), ("late_rows", "rows", 4)]
        records = [dict(log(110 + i, "panel_" + name), args={key: v})
                   for i, (name, key, v) in enumerate(values)]
        for start, concurrent in ((50, True), (45, False)):
            result = sample([refresh, span(start, "viewer_layout_ahead", 5), *records], 10)
            self.assertEqual(result[0]["timing"], dict(total_us=18, max_us=12, rows_1_2=2, rows_3_10=1,
                                                       rows_over_10=1, frame=2, row=31, offset_us=40,
                                                       max_in_layout=concurrent))
        zero = [dict(e, args=dict.fromkeys(e["args"], 0)) for e in records]
        result = sample([refresh, span(10, "viewer_layout_ahead", 5), *zero], 10)
        self.assertFalse(result[0]["timing"]["max_in_layout"])
        with self.assertRaisesRegex(ValueError, "missing row timing"):
            sample([refresh, *records, span(120, "refresh_fast", 10), dict(records[-1], ts=130)], 10)
        for bad in (records[1:], [records[0], *records], [dict(records[0], ts=109), *records[1:]],
                    [*records[:4], dict(records[4], args=dict(offset_us=101)), *records[5:]],
                    [zero[0], *records[1:]], [*records[:5], zero[5], *records[6:]]):
            with self.assertRaises(ValueError):
                sample([refresh, *bad], 10)

    def test_navigation_counts_only_power_off_during_a_turn_wait(self):
        turns = suite["navigation"]
        presses = [dict(ts=10, shown_us=30), dict(ts=25), dict(ts=40, shown_us=70)]
        events = [span(12, "refresh_fast", 28), log(41, "response: waiting for turn"),
                  log(62, "response: turn wait ended"), span(60, "panel_power_off", 10),
                  span(72, "refresh_half", 38), span(114, "panel_power_off", 10),
                  log(130, "response: done late_us=0 abandoned=0 size=30 book=01a.epub")]
        result = turns(events, 7, presses)
        self.assertEqual(result, dict(refreshes=["fast", "half"], waits_us=[21], notices=0,
                                      powered_off=1, gaps_us=[15, 15]))
        with self.assertRaises(ValueError):
            turns(events[:2] + events[3:], 7, presses)
        with self.assertRaises(ValueError):
            turns(events[1:], 7, presses)
        events += [log(63, "book: chapter 3: the viewer shows the note before it frees its memory"),
                   span(65, "refresh_half", 5)]
        self.assertEqual(turns(events, 7, presses)["notices"], 1)

    def test_paced_reversal_accepts_cancellation_but_requires_every_dispatch(self):
        events = trial()[:6] + [
            log(6, "response: start paced cold 5"),
            span(10, "press_to_dispatch", 1), span(10, "press_to_refresh", 2),
            span(10, "press_to_shown", 40), span(12, "refresh_fast", 38),
            span(40, "press_to_dispatch", 1, 4), log(51, "book: chapter 2 at 1+204, 14 lines, 285 glyphs:"),
            span(40, "press_to_refresh", 24, 4), span(40, "press_to_shown", 66, 4),
            span(64, "refresh_fast", 42), span(70, "press_to_dispatch", 1), span(100, "press_to_dispatch", 1, 4),
            log(107, "book: chapter 2 at 0+0, 12 lines, 249 glyphs:"),
            log(120, "response: done late_us=2 abandoned=1 size=30 book=01a.epub")]
        result = suite["analyze"](events, HEAP, "paced", "cold", 5)
        self.assertNotIn("last_shown_us", result)
        self.assertEqual(result["sequence_us"], 96)
        with self.assertRaises(ValueError):
            suite["analyze"]([e for e in events if e.get("ts") != 100], HEAP, "paced", "cold", 5)

    def test_cancel_counts_only_current_attempt(self):
        result = suite["interruption"](trial() + [
            span(1, "import_piece", 2), span(6, "import_piece", 3),
            log(22, "book: chapter 3: a press abandons its import ahead")], 11)
        self.assertEqual(result["cancel_us"], 11)
        self.assertEqual(result["abandoned_pieces"], 1)

    def test_sleep_uses_hold_and_reopens_saved_text(self):
        events = trial()[:7] + [
            log(5, "book: its place is saved, chapter 2 at 0+0, in 1 ms"),
            log(6, "response: start sleep cold 5"),
            span(11, "press_to_dispatch", 1, 6),
            span(20, "viewer_import_ahead", 4),
            span(21, "hold_to_dispatch", 3, 6),
            log(25, "book: sleep abandons the import ahead"),
            log(27, "book: memory restored heap free=100"),
            span(21, "press_to_sleep", 60),
        ]
        result = suite["analyze"](events, HEAP, "sleep", "cold", 5)
        self.assertEqual(result["cancel_us"], 4)
        with self.assertRaises(ValueError):
            suite["analyze"](events[:-1], HEAP, "sleep", "cold", 5)
        wake = [log(1, "book: where it was left: chapter 2 at 0+0"), trial()[5],
                log(5, "response: wake"), trial()[-1]]
        self.assertEqual(suite["check_wake"](wake, HEAP)["page_at_us"], 4)
        with self.assertRaises(ValueError):
            suite["check_wake"](wake[1:], HEAP)

    def test_pressure_requires_reservation_and_checks_raw_allocation_failures(self):
        check = suite["pressure_result"]
        text = ("response: workspace bytes=175300 held=24\n"
                "book: verified EPUB directory\nmap_pool_refused=0[0..0]\n")
        memory = {"allocation_failures": 0}
        self.assertEqual(check(text, memory, "forward")["workspace_bytes"], 175300)
        with self.assertRaises(ValueError):
            check(text, memory, "switch")
        self.assertEqual(check(text + "book: verified EPUB directory", memory, "switch")["epub_checks"], 2)
        for bad in (text.replace("held=24", "held=0"), text.replace("verified", "skipped"),
                    text.replace("refused=0", "refused=1"), text + "heap allocation failed: 26000 bytes",
                    text + "no memory to check the EPUB"):
            with self.assertRaises(ValueError):
                check(bad, memory, "forward")
        with self.assertRaises(ValueError):
            check(text, {"allocation_failures": 1}, "forward")

    def test_missed_target_is_a_separate_population(self):
        first = analyze(trial())
        second = analyze([e for e in trial() if e["name"] != "viewer_import_ahead"])
        self.assertEqual(second["restore_us"], 79)
        with tempfile.TemporaryDirectory() as tmp:
            suite["report"](Path(tmp), [dict(path="a", **first), dict(path="b", **second)])
            groups = json.loads((Path(tmp) / "summary.json").read_text())["stats"]
            self.assertEqual(set(groups), {"forward cold overlap", "forward cold gap"})
        self.assertEqual(suite["distribution"](range(1, 101))["p95"], 95)


if __name__ == "__main__":
    unittest.main()
