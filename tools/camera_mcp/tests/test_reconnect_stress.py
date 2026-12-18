#!/usr/bin/env python3
"""H02 software analogue: many HELLO reconnects against the host simulator.

This is not a hardware pass. Design H02 requires the same loop on a selected body.
"""
from __future__ import annotations

import json
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ML = ROOT.parents[1]
SIM_DIR = ML / "modules" / "mcp_usb" / "tests"

sys.path.insert(0, str(ROOT))
from camera_mcp.transport import SimTransport  # noqa: E402


class ReconnectStressTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim"])

    def test_hello_reconnect_cycles(self):
        cycles = 100
        last_boot = None
        for i in range(cycles):
            tx = SimTransport()
            try:
                hello = tx.connect()
                self.assertEqual(hello.get("magic"), "MLMP")
                self.assertEqual(hello.get("platform"), "5D4.133")
                self.assertTrue(hello.get("boot_id"))
                self.assertTrue(hello.get("lease_id"))
                last_boot = hello.get("boot_id")
                reply = tx.rpc(
                    {
                        "jsonrpc": "2.0",
                        "id": 1,
                        "method": "tools/call",
                        "params": {"name": "camera_info", "arguments": {}},
                    }
                )
                self.assertNotIn("error", reply)
                result = reply.get("result") or {}
                self.assertFalse(result.get("isError"), msg=json.dumps(result)[:400])
            finally:
                tx.close()
            # Fresh transport per cycle mimics USB re-claim after GOODBYE.
            self.assertIsNotNone(last_boot)
        self.assertEqual(cycles, 100)

    def test_transport_reconnect_method(self):
        tx = SimTransport()
        try:
            first = tx.connect()
            second = tx.reconnect()
            self.assertEqual(first.get("platform"), second.get("platform"))
            self.assertEqual(second.get("magic"), "MLMP")
            reply = tx.rpc(
                {
                    "jsonrpc": "2.0",
                    "id": 2,
                    "method": "tools/list",
                    "params": {},
                }
            )
            self.assertIn("result", reply)
            self.assertTrue(reply["result"].get("tools"))
        finally:
            tx.close()


if __name__ == "__main__":
    unittest.main()
