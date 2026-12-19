"""Grant expiry must track camera wall clock + elapsed, not a frozen HELLO time."""
from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from camera_mcp.hmacgrant import camera_now, make_grant


class GrantClockTests(unittest.TestCase):
    def test_camera_now_adds_elapsed(self) -> None:
        hello = {"camera_unix_time": 1_700_000_000}
        self.assertEqual(camera_now(hello), 1_700_000_000)
        with mock.patch("camera_mcp.hmacgrant.time.monotonic", return_value=190.0):
            self.assertEqual(camera_now(hello, hello_mono=100.0), 1_700_000_090)

    def test_elapsed_grant_outlives_frozen_hello_snapshot(self) -> None:
        frozen = make_grant("boot", "lea", "op1", "fs_mkdir", "a" * 64, 7, 2, now=1_700_000_000)
        live = make_grant("boot", "lea", "op2", "fs_mkdir", "b" * 64, 7, 2, now=1_700_000_090)
        self.assertEqual(int(frozen.split(":")[1]), 1_700_000_060)
        self.assertEqual(int(live.split(":")[1]), 1_700_000_150)
        self.assertGreater(int(live.split(":")[1]), int(frozen.split(":")[1]))


if __name__ == "__main__":
    unittest.main()
