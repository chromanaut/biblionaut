"""Tests how tools/reader-workloads.py checks and summarizes a run, on logs and
timelines written here. Runs no timed workload."""

import json
import runpy
import tempfile
import unittest
from pathlib import Path

suite = runpy.run_path(str(Path(__file__).resolve().parents[2] / "tools/reader-workloads.py"))
Failure = suite["Failure"]
SUMMARY = """=== boot 1 timings ===
span\tcount\tp50_us\tp95_us\tp99_us\tmax_us\tover_5ms\tover_20ms
reader/app_turn\t2\t0\t6000\t6000\t6000\t1\t0
"""
TURN = "boot=1 start_us=30 turn_us=6000 screen_us=5500 other_us=500 hw/sd_read=1000 reader/viewer_page=4500"
COVER = "book: chapter 1 at 0+0, 1 line, 1 glyph:"
START = "book: chapter 2 at 0+0, 4 lines, 40 glyphs:"
NEXT = "book: chapter 2 at 1+2, 3 lines, 30 glyphs:"
SAVED = "book: its place is saved, chapter 2 at 0+0, in 3 ms"


class ReaderWorkloads(unittest.TestCase):
    def test_jobs_match_the_selected_mode_and_workload(self):
        check = suite["check_jobs"]
        picture = {"picture": {"steps": 1}}
        check("pictures-cold", "both", picture)
        check("pictures-warm", "picture", {})
        check("ahead", "import", {"import": {"steps": 2}})
        for name, mode, jobs in (("reading", "serial", picture), ("ahead", "import", picture),
                                 ("pictures-cold", "picture", {}), ("ahead", "both", {"import": {"steps": 0}})):
            with self.assertRaises(Failure):
                check(name, mode, jobs)

    def test_scheduling_keeps_waits_separate_and_counts_local_work(self):
        scheduling = suite["scheduling"]
        def event(name, duration, **args):
            return dict(ph="X", cat="hw" if name in ("job_queue", "job_run") else "core",
                        tid=2, name=name, dur=duration, args=args)

        sample = scheduling.summarize([
            event("job_queue", 4, source=2), event("job_local", 0, source=3),
            event("job_run", 19, steps=1), event("job_wait", 25, source=2),
            event("job_queue", 1, source=3), event("job_run", 0, steps=0),
            event("job_cancel", 2, source=3), event("slice_limit", 1), event("slice_input", 500),
            event("job_queue", 5), event("job_run", 7), event("job_queue", 3, source=3)])
        jobs = sample["jobs"]
        self.assertEqual(jobs["import"]["run"]["total"], 19)
        self.assertEqual(jobs["import"]["wait"]["max"], 25)
        self.assertEqual(jobs["picture"]["run"]["n"], 1)
        self.assertEqual(jobs["picture"]["queue"]["n"], 2)
        self.assertEqual(jobs["picture"]["local"], 1)
        self.assertEqual(jobs["picture"]["cancel"]["max"], 2)
        self.assertEqual(jobs["unknown"]["run"]["max"], 7)
        self.assertEqual(sample["timings_us"]["slice_limit"]["n"], 1)
        self.assertEqual(sample["timings_us"]["slice_input"]["max"], 500)
        self.assertEqual(scheduling.distribution(range(1, 101))["p95"], 95)
        self.assertIn("picture", "\n".join(scheduling.table([("fixture", sample)])))

    def test_card_calls_by_turn_and_task(self):
        scheduling = suite["scheduling"]

        def span(name, ts, dur, tid=1):
            return dict(ph="X", cat="hw" if name.startswith("sd_") else "reader",
                        tid=tid, name=name, ts=ts, dur=dur)

        sample = scheduling.summarize([
            span("sd_read", 2, 8), span("sd_sync", 10, 3), span("sd_sync", 15, 4),
            span("sd_sync", 12, 2, tid=2), span("app_turn", 1, 19),
            span("sd_sync", 20, 7), span("library_title_save", 20, 8), span("app_turn", 20, 10),
            span("app_turn", 31, 10)])
        self.assertEqual(sample["syncs_per_turn"]["max"], 2)
        self.assertEqual(sample["syncs_per_turn"]["total"], 3)
        self.assertEqual(sample["syncs_per_turn"]["n"], 3)
        self.assertEqual(sample["timings_us"]["sd_sync"]["max"], 7)
        self.assertIn("| card | 8 | - | 7 | 8 | 2 |", scheduling.table([("card", sample)]))

    def test_import_piece_storage_counts_only_time_inside_the_step_on_its_task(self):
        scheduling = suite["scheduling"]

        def span(name, ts, dur, tid=1):
            return dict(ph="X", cat="hw" if name.startswith("sd_") else "epub",
                        tid=tid, name=name, ts=ts, dur=dur)

        # Two adjacent pieces. The write crosses the boundary, the sync
        # overlaps it and the other task's read belongs to neither.
        calls = [span("sd_read", 10, 20, tid=2), span("sd_read", 6, 6),
                 span("sd_sync", 22, 5), span("sd_write", 18, 6),
                 span("sd_write_blocks", 14, 1), span("sd_read", 30, 2)]
        steps = [span("import_piece", 20, 10), span("import_piece", 10, 10)]
        sample = scheduling.summarize(iter(calls + steps))
        times = sample["timings_us"]
        self.assertEqual(times["import_piece_storage"], scheduling.distribution([4, 7]))
        self.assertEqual(times["import_piece_other"], scheduling.distribution([6, 3]))
        self.assertIn("| cold | 2 | 10 | 20 | 11 | 9 |", scheduling.table([("cold", sample)]))
        self.assertNotIn("import_piece", scheduling.summarize(calls)["timings_us"])
        self.assertEqual(scheduling.summarize(steps)["timings_us"]["import_piece_storage"]["total"], 0)

    def test_press_storage_tracks_calls_in_flight_and_calls_started_before_dispatch(self):
        scheduling = suite["scheduling"]

        def call(name, ts, dur, tid=1, **args):
            return dict(ph="X", cat="hw", tid=tid, name=name, ts=ts, dur=dur, args=args)

        def press(ts, dur, button):
            return dict(ph="X", cat="reader", tid=1, name="press_to_dispatch", ts=ts, dur=dur,
                        args=dict(button=button))

        # The update starts before either press. The first dispatch precedes the close.
        # The map lies inside the open, and the worker's read overlaps both presses.
        sample = scheduling.summarize(iter([
            call("sd_stat", 4, 6), call("sd_map", 9, 5), call("sd_open", 7, 10, mode=2),
            call("sd_read", 10, 15, tid=2), press(12, 10, 4), press(10, 6, 5),
            call("sd_close", 17, 2), call("sd_read", 20, 10), call("sd_write", 22, 6)]))
        waits = sample["dispatch_storage"]
        self.assertEqual([(w["button"], w["call"], w["start_us"], w["overlap_us"]) for w in waits],
                         [(5, "sd_open", -3, 6), (4, "sd_open", -5, 5), (4, "sd_close", 5, 2),
                          (4, "sd_read", 8, 2)])
        self.assertEqual(waits[0]["duration_us"], 10)
        self.assertEqual(sample["timings_us"]["sd_map"]["max"], 5)
        table = scheduling.table([("test", sample)])
        self.assertIn("| test | 6 | 10 | 2 | 5 |", table)
        self.assertIn("| test | 10 | 5 | 6 | sd_open (update) | -3 | 6 |", table)
        self.assertIn("| test | 12 | 4 | 10 | sd_read | +8 | 2 |", table)

        created = scheduling.summarize([call("sd_open", 7, 10, mode=3), press(10, 6, 5)])
        self.assertIn("| test | 10 | 5 | 6 | sd_open (update or create) | -3 | 6 |", scheduling.table([("test", created)]))

    def test_open_includes_the_map_once_and_old_captures_need_no_metadata(self):
        scheduling = suite["scheduling"]
        events = [dict(ph="X", cat="epub", tid=0, name="import_piece", ts=0, dur=20),
                  dict(ph="X", cat="hw", tid=0, name="sd_map", ts=4, dur=5),
                  dict(ph="X", cat="hw", tid=0, name="sd_open", ts=2, dur=9),
                  dict(ph="X", cat="hw", tid=0, name="sd_close", ts=12, dur=2)]
        sample = scheduling.summarize(events)
        self.assertEqual(sample["timings_us"]["import_piece_storage"]["total"], 11)
        old = scheduling.summarize(events[:1])
        old.pop("dispatch_storage")
        self.assertFalse(any("Stat max" in line for line in scheduling.table([("old", old)])))

    def test_turns_by_boot(self):
        tables = suite["summaries"](SUMMARY + SUMMARY.replace("boot 1", "boot 2"))
        turns = suite["slow_turns"](TURN + "\n" + TURN.replace("boot=1", "boot=2"), tables)
        self.assertEqual(tables[1]["reader/app_turn"]["p50_us"], 0)
        self.assertEqual(turns[1], turns[2])
        self.assertEqual(sum(turns[1][0]["operations"].values()), 6000)
        for invalid in ("", TURN + " incomplete", TURN.replace("other_us=500", "other_us=501")):
            with self.assertRaises(Failure):
                suite["slow_turns"](invalid, {1: tables[1]})
        with self.assertRaises(Failure):
            suite["summaries"](SUMMARY.replace("app_turn", "viewer_page"))

    def test_library_requires_navigation_and_persistence(self):
        logs = ["library: 24 books, the mark on 2", "library: 24 books, the mark on 1",
                "library: read 24 titles in 23 ms", "book: 0.epub: 3 chapters,", COVER]
        check = suite["check_path"]
        check("library", [logs])
        for bad in (logs[1:], logs[:2] + logs[3:], logs + ["library: could not keep a title (card)"]):
            with self.assertRaises(Failure):
                check("library", [bad])

    def test_reading(self):
        check = suite["check_path"]
        third = NEXT.replace("1+2", "2+3")
        check("reading", [[COVER, START, NEXT, third, NEXT, START, SAVED]])
        with self.assertRaises(Failure):
            check("reading", [[COVER, START, NEXT, third, third, START, SAVED]])

    def test_reflow_requires_a_page_after_the_change(self):
        check = suite["check_path"]
        setting = "book: menu: Text: Noto Sans, Small, Left, margin 9 px"
        check("reflow", [[COVER, START, setting, START, SAVED]])
        with self.assertRaises(Failure):
            check("reflow", [[COVER, START, START, setting, SAVED]])

    def test_switch_requires_the_other_book(self):
        check = suite["check_path"]
        first = "book: 0.epub: 10 chapters, 5 pictures"
        second = "book: 1.epub: 12 chapters, 2 pictures"
        check("switch", [[first, COVER, second, COVER]])
        with self.assertRaises(Failure):
            check("switch", [[first, COVER, first, COVER]])

    def test_burst(self):
        logs = [COVER, START, NEXT, START, SAVED]
        events = [{"pid": 2, "name": "process_name", "ph": "M", "args": {"name": "test (boot 1)"}}]
        events.extend({"pid": 2, "ph": "i", "cat": "log", "name": line} for line in logs)
        for name in ("press_to_refresh", "press_to_shown"):
            for i, button in enumerate((1, 5, 5, 4)):
                events.append({"pid": 2, "ph": "X", "cat": "reader", "name": name, "ts": i,
                               "args": {"button": button}, "dur": 10 + i})
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "summary.tsv").write_bytes(SUMMARY.encode())
            (folder / "slow.txt").write_bytes(TURN.encode())
            timeline = folder / "timeline.json"
            timeline.write_bytes(json.dumps({"traceEvents": events}).encode())
            result = suite["analyze"]("burst", folder)
            self.assertEqual(result["boots"][0]["press_to_shown"], [12, 13])
            events.append({"pid": 2, "ph": "C", "name": "stream_lost", "args": {"value": 1}})
            timeline.write_bytes(json.dumps({"traceEvents": events}).encode())
            with self.assertRaisesRegex(Failure, "lost data"):
                suite["analyze"]("burst", folder)
        for wrong in ([COVER, START, SAVED], [COVER, START, NEXT, SAVED], logs[:-1]):
            with self.assertRaises(Failure):
                suite["check_path"]("burst", [wrong])

    def test_wake(self):
        first = [COVER, START, SAVED, "book: asleep"]
        check = suite["check_path"]
        check("sleep", [first, [START]])
        for boots in ([first], [first, [COVER]], [first[:-1], [START]]):
            with self.assertRaises(Failure):
                check("sleep", boots)

    def test_import_overlap(self):
        logs = [COVER, START, COVER]
        check = suite["check_path"]
        with self.assertRaises(Failure):
            check("ahead", [logs])
        logs.insert(1, "book: chapter 2 has not been imported: the viewer imports it ahead")
        self.assertEqual(check("ahead", [logs]), "no interruption observed")
        logs.insert(2, "book: a press ends the import ahead between two chapters")
        self.assertEqual(check("ahead", [logs]), "interrupted between chapters")

    def test_cold_and_warm_are_distinct(self):
        check = suite["check_path"]
        cold = [COVER, "book: picture 1 made from a JPEG"]
        warm = [COVER, "book: picture 1 from the cache"]
        check("pictures-cold", [cold])
        check("pictures-warm", [warm])
        with self.assertRaises(Failure):
            check("pictures-warm", [cold])


if __name__ == "__main__":
    unittest.main()
