"""Grant expiry must track camera wall clock + elapsed, not a frozen HELLO time."""
from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from camera_mcp.hmacgrant import camera_now, make_grant, session_key


class GrantClockTests(unittest.TestCase):
    def test_operator_key_file(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "key"
            with mock.patch.dict(os.environ, {"CAMERA_MCP_GRANT_KEY_FILE": str(path)}):
                with self.assertRaises(ValueError):
                    session_key()
                for data in (b"", bytes(32), b"x" * 31, b"x" * 33):
                    path.write_bytes(data)
                    with self.assertRaises(ValueError):
                        session_key()
                path.write_bytes(bytes(range(32)))
                self.assertEqual(session_key(), bytes(range(32)))

    def test_camera_now_adds_elapsed(self) -> None:
        hello = {"camera_unix_time": 1_700_000_000}
        self.assertEqual(camera_now(hello), 1_700_000_000)
        with mock.patch("camera_mcp.hmacgrant.time.monotonic", return_value=190.0):
            self.assertEqual(camera_now(hello, hello_mono=100.0), 1_700_000_090)

    def test_elapsed_grant_outlives_frozen_hello_snapshot(self) -> None:
        frozen = make_grant("boot", "lea", "op1", "fs_mkdir", "a" * 64, 7, 2, key=bytes(range(32)), now=1_700_000_000)
        live = make_grant("boot", "lea", "op2", "fs_mkdir", "b" * 64, 7, 2, key=bytes(range(32)), now=1_700_000_090)
        self.assertEqual(int(frozen.split(":")[1]), 1_700_000_060)
        self.assertEqual(int(live.split(":")[1]), 1_700_000_150)
        self.assertGreater(int(live.split(":")[1]), int(frozen.split(":")[1]))


if __name__ == "__main__":
    unittest.main()
