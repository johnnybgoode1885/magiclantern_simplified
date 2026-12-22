#!/usr/bin/env python3
"""UsbTransport framing and slot handling without USB hardware."""
from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from camera_mcp import transport  # noqa: E402
from camera_mcp.transport import UsbTransport  # noqa: E402


def fetch_frame(state: int, total: int = 0, offset: int = 0, payload: bytes = b"") -> bytes:
    return b"MLMP" + struct.pack("<HHIIII", 1, 0, state, total, offset, len(payload)) + payload


class CancelSlotTests(unittest.TestCase):
    def test_cancel_then_slot_error_acks_the_slot(self):
        tx = UsbTransport.__new__(UsbTransport)
        tx.req = 5
        tx.broken = False
        calls = []
        fetches = iter([fetch_frame(0), fetch_frame(2)])

        def call(sub, p2, p3, p4, p5, payload):
            calls.append(sub)
            if sub == transport.FETCH:
                return 0x2001, next(fetches)
            return 0x2001, b""

        tx.call = call
        tx.cancel_check = lambda: True
        with self.assertRaises(RuntimeError):
            tx.rpc({"jsonrpc": "2.0", "id": 1, "method": "ping"})
        self.assertEqual(calls[-1], transport.ACK, calls)


if __name__ == "__main__":
    unittest.main()
