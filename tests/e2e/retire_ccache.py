#!/usr/bin/env python3
"""Tests tools/retire-ccache.py with a simulated GitHub cache inventory.

  retire_ccache.py TOOLS_FOLDER
"""

import json
import os
import runpy
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

retire = runpy.run_path(str(Path(sys.argv.pop(1)) / "retire-ccache.py"))
MAIN = "refs/heads/main"
HOST = "ccache-v2-Linux-X64-debug-host"
KEY = HOST + "-main-42-2"
ENV = dict(GITHUB_REPOSITORY="example/repo", GITHUB_REF=MAIN, GITHUB_EVENT_NAME="push",
           GITHUB_RUN_ID="42", GITHUB_RUN_ATTEMPT="2", RUNNER_OS="Linux", RUNNER_ARCH="X64")


def entry(number, key, **overrides):
    row = dict(id=number, key=key, ref=MAIN, version="v", size_in_bytes=123,
               created_at=f"2027-01-01T00:00:{number:02d}Z")
    row.update(overrides)
    return row


def pages(*groups):
    return json.dumps([{"actions_caches": group} for group in groups])


class RetireCcache(unittest.TestCase):
    def test_only_older_matching_caches(self):
        old = HOST + "-main-41-1"
        rows = [
            entry(1, old), entry(2, HOST + "-main-42-1"), entry(3, HOST + "-2026-12-31"),
            entry(4, old, version="different"), entry(5, old, ref="refs/pull/1/merge"),
            entry(6, old.replace("host", "window")), entry(7, old.replace("Linux", "Windows")),
            entry(8, HOST + "-pr"), entry(9, HOST), entry(10, KEY), entry(11, HOST + "-main-43-1"),
            entry(12, old, created_at="2027-01-01T00:00:10.000Z"),
        ]
        self.assertEqual(retire["replaced"](rows, KEY), [1, 2, 3])

    def test_board_replaces_its_legacy_configurations(self):
        for board, legacy in [("esp32c3-xteink", "esp32c3-x4"), ("esp32s3-papers3", "esp32s3-papers3"),
                              ("esp32s31-metalio4plus", "esp32s31-metalio4plus")]:
            prefix = "ccache-v2-Linux-X64-"
            key = prefix + board + "-all-main-42-2"
            rows = [entry(i, prefix + legacy + "-" + variant + "-2026-12-31")
                    for i, variant in enumerate(("default", "viewer", "jobs"), 1)]
            rows += [entry(4, prefix + "esp32s3-t5-all-main-41-1"), entry(5, key)]
            self.assertEqual(retire["replaced"](rows, key), [1, 2, 3])

    @patch.dict(os.environ, ENV, clear=True)
    @patch("time.sleep")
    @patch("subprocess.run")
    @patch("subprocess.check_output")
    def test_wait_for_upload_and_read_all_pages(self, inventory, delete, sleep):
        old = entry(1, HOST + "-main-41-1")
        inventory.side_effect = [pages([old]), pages([entry(2, KEY)], [old])]
        retire["main"](KEY)
        sleep.assert_called_once_with(1)
        self.assertIn("--paginate", inventory.call_args.args[0])
        delete.assert_called_once()
        self.assertEqual(delete.call_args.args[0], ["gh", "api", "--method", "DELETE",
                                                   "repos/example/repo/actions/caches/1"])

    @patch.dict(os.environ, ENV, clear=True)
    @patch("time.sleep")
    @patch("subprocess.run")
    @patch("subprocess.check_output")
    def test_unconfirmed_save_preserves_previous_cache(self, inventory, delete, sleep):
        old = entry(1, HOST + "-main-41-1")
        for new in ([], [entry(2, KEY, size_in_bytes=0)], [entry(2, KEY, version="")],
                    [entry(2, KEY, ref="refs/pull/1/merge")], [entry(2, KEY), entry(3, KEY)]):
            inventory.return_value = pages([old] + new)
            retire["main"](KEY)
        delete.assert_not_called()

    @patch("subprocess.run")
    @patch("subprocess.check_output")
    def test_wrong_run_never_contacts_github(self, inventory, delete):
        for change in (dict(GITHUB_REF="refs/heads/topic"), dict(GITHUB_EVENT_NAME="pull_request"),
                       dict(GITHUB_RUN_ATTEMPT="1"), dict(RUNNER_ARCH="ARM64"), dict(GITHUB_RUN_ID="41")):
            with patch.dict(os.environ, {**ENV, **change}, clear=True), self.assertRaises(SystemExit):
                retire["main"](KEY)
        inventory.assert_not_called()
        delete.assert_not_called()


if __name__ == "__main__":
    unittest.main()
