#!/usr/bin/env python3
import unittest
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import hw_gates  # noqa: E402


class HwGateParseTests(unittest.TestCase):
    def test_stdio_ok_requires_camera_info_not_mlmp(self):
        stdout = "\n".join([
            '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-11-25"}}',
            '{"jsonrpc":"2.0","id":2,"result":{"tools":[]}}',
            '{"jsonrpc":"2.0","id":3,"result":{"isError":false,"structuredContent":{"ok":true,"result":{"model":"5D4"}}}}',
        ])
        self.assertTrue(hw_gates.hello_stdio_ok(stdout))
        self.assertFalse(hw_gates.hello_stdio_ok('{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-11-25"}}\nMLMP'))

    def test_absent_usb_is_not_a_pass(self):
        if hw_gates.find_canon():
            self.skipTest("Canon USB present; hardware pass is operator-run")
        self.assertEqual(hw_gates.find_canon(), [])

    def test_lsusb_path_when_serial_empty(self):
        lines = ["Bus 006 Device 035: ID 04a9:3281 Canon, Inc. Canon Digital Camera"]
        self.assertEqual(hw_gates.canon_usb_paths(lines), ["6:35"])
        self.assertEqual(hw_gates.canon_usb_paths([]), [])


if __name__ == "__main__":
    unittest.main()
