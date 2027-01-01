"""Tests tools/clear-tour-cache.py with a simulated serial port, without a
device or pyserial.
"""

import runpy
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

tool = runpy.run_path(str(Path(__file__).resolve().parents[2] / "tools/clear-tour-cache.py"))


class ClearTourCache(unittest.TestCase):
    def test_targets(self):
        command = tool["command"]
        self.assertEqual(command(None), b"BN-CACHE CLEAR ALL\n")
        self.assertEqual(command("One book.EPUB"), b"BN-CACHE CLEAR BOOK One book.EPUB\n")
        for invalid in ("", "ALL", "a.epub\nALL", "../book.epub", ".hidden.epub", "a" * 244 + ".epub"):
            with self.assertRaises(ValueError):
                command(invalid)

    @patch("time.sleep")
    def test_split_reply_and_boot_noise(self, _):
        request = tool["command"]("01a.epub")
        port = Mock()
        port.read_until.side_effect = [b"boot\n", b"BN-CACHE rea", b"dy\r\n", b"card\n", b"BN-CACHE result ok\n"]
        port.write.return_value = len(request)
        tool["clear"](port, request)
        port.write.assert_called_once_with(request)

    @patch("time.sleep")
    def test_requires_prompt_and_success(self, _):
        request = tool["command"](None)
        port = Mock()
        port.read_until.side_effect = [b"BN-CACHE ready?\n"]
        with self.assertRaises(ValueError):
            tool["clear"](port, request)
        port.write.assert_not_called()
        port.read_until.side_effect = [b"BN-CACHE ready\n", b"BN-CACHE result failed\n"]
        port.write.return_value = len(request)
        with self.assertRaisesRegex(ValueError, "failed"):
            tool["clear"](port, request)


if __name__ == "__main__":
    unittest.main()
