#!/usr/bin/env python3
"""UsbTransport framing and slot handling without USB hardware."""
from __future__ import annotations

import struct
import sys
import time
import unittest
from unittest.mock import Mock, patch
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from camera_mcp import transport  # noqa: E402
from camera_mcp.transport import UsbTransport  # noqa: E402

OP = UsbTransport.OPCODE


class BulkIn:
    """Device-to-host pipe: a USB read ends at a short packet or a full buffer."""

    wMaxPacketSize = 512
    bEndpointAddress = 0x81

    def __init__(self):
        self.packets: list[bytes] = []
        self.largest_read = 0

    def send(self, container: bytes, zlp: bool = False) -> None:
        mps = self.wMaxPacketSize
        for i in range(0, len(container), mps):
            self.packets.append(container[i:i + mps])
        if zlp and len(container) % mps == 0:
            self.packets.append(b"")

    def read(self, size, timeout=None):
        self.largest_read = max(self.largest_read, size)
        out = b""
        while self.packets:
            pkt = self.packets[0]
            if len(out) + len(pkt) > size:
                if out:
                    break
                raise OSError("LIBUSB_ERROR_OVERFLOW")
            self.packets.pop(0)
            out += pkt
            if len(pkt) < self.wMaxPacketSize or len(out) == size:
                return out
        if not out and not self.packets:
            raise TimeoutError("LIBUSB_ERROR_TIMEOUT")
        return out


class BulkOut:
    bEndpointAddress = 0x02

    def __init__(self):
        self.written: list[bytes] = []

    def write(self, data, timeout=None):
        self.written.append(bytes(data))
        return len(data)


class Dev:
    def clear_halt(self, ep):
        pass


def container(kind: int, code: int, tid: int, payload: bytes = b"") -> bytes:
    return struct.pack("<IHHI", 12 + len(payload), kind, code, tid) + payload


def make_tx() -> tuple[UsbTransport, BulkIn]:
    tx = UsbTransport.__new__(UsbTransport)
    tx.ep_in, tx.ep_out, tx.ep_int = BulkIn(), BulkOut(), None
    tx.dev = Dev()
    tx.tid = 0
    tx.req = 1
    tx.broken = False
    tx._rx = b""
    return tx, tx.ep_in


class FramingTests(unittest.TestCase):
    def test_zlp_after_packet_multiple_data_phase(self):
        tx, ep = make_tx()
        payload = bytes((i * 7) & 0xFF for i in range(1024 - 12))
        ep.send(container(2, OP, 1, payload), zlp=True)
        ep.send(container(3, 0x2001, 1))
        rc, data = tx._command(OP, [5, 0, 0, 0, 0], expect_in=True)
        self.assertEqual(rc, 0x2001)
        self.assertEqual(data, payload)
        self.assertFalse(tx.broken)

    def test_response_with_params_instead_of_data_phase(self):
        tx, ep = make_tx()
        ep.send(container(3, 0x2019, 1, struct.pack("<II", 7, 8)))
        rc, data = tx._command(OP, [2, 1, 0, 16384, 0], expect_in=True)
        self.assertEqual((rc, data), (0x2019, b""))
        self.assertEqual(tx.params, (7, 8))
        ep.send(container(3, 0x2001, 2))
        rc, _ = tx._command(OP, [3, 1, 0, 0, 0])
        self.assertEqual(rc, 0x2001)
        self.assertFalse(tx.broken)

    def test_garbled_response_length_is_refused_without_a_huge_read(self):
        tx, ep = make_tx()
        ep.send(struct.pack("<IHHI", 0x7FFFFFF0, 3, 0x2001, 1) + bytes(20))
        with self.assertRaises(RuntimeError):
            tx._command(OP, [3, 1, 0, 0, 0])
        self.assertTrue(tx.broken)
        self.assertLessEqual(ep.largest_read, 65536)

    def test_large_data_phase_then_response(self):
        tx, ep = make_tx()
        payload = bytes((i * 13) & 0xFF for i in range(65536))
        ep.send(container(2, OP, 1, payload))
        ep.send(container(3, 0x2001, 1))
        rc, data = tx._command(OP, [5, 1, 0, 0, 65536], expect_in=True)
        self.assertEqual((rc, data), (0x2001, payload))
        self.assertEqual(tx.params, ())

    def test_movie_piece_has_its_place_in_the_response(self):
        tx, ep = make_tx()
        payload = bytes(3 << 20)
        ep.send(container(2, 0xA1EE, 1, payload))
        ep.send(container(3, 0x2001, 1, struct.pack("<5I", len(payload), 4, 1 | 9 << 4, 5, 1)))
        rc, data = tx._command(0xA1EE, [1, 4, 0, 0, 0], expect_in=True, bulk=13 << 20)
        self.assertEqual((rc, len(data), tx.params), (0x2001, len(payload), (len(payload), 4, 0x91, 5, 1)))

    def test_canons_event_list_is_emptied(self):
        tx, _ = make_tx()
        lists, sent, kept = [bytes(65000), bytes(40), bytes(8)], [], []

        def command(op, params, **kw):
            sent.append(op)
            return (0x2001, lists.pop(0)) if op == 0x9116 else (0x2001, b"answer")
        tx._command, tx.keep_events = command, lambda data: kept.append(len(data))
        for _ in range(3):
            self.assertEqual(tx.call(2, 1, 0, 0, 0, b""), (0x2001, b"answer"))
        self.assertEqual(sent, [OP, 0x9116, 0x9116, OP, OP])        # a long list takes a second look
        self.assertEqual(kept, [65000, 40])
        tx._collected -= 5
        tx.call(2, 1, 0, 0, 0, b"")
        self.assertEqual(sent[-2:], [OP, 0x9116])
        tx._collected -= 5                                          # no events left to give: IndexError
        self.assertEqual(tx.call(2, 1, 0, 0, 0, b""), (0x2001, b"answer"))

    def test_event_mode_is_only_for_programs_that_read_events(self):
        for wanted in (False, True):
            tx, _ = make_tx()
            tx.EVENT_MODE, sent = wanted, []
            tx._command = lambda op, params, **kw: sent.append(op) or (0x2001, b"")
            tx._negotiate_remote()
            self.assertEqual(0x9115 in sent, wanted)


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

    def test_fetch_timeout_cancels_and_acks_the_slot(self):
        tx = UsbTransport.__new__(UsbTransport)
        tx.req = 5
        tx.broken = False
        tx.fetch_wait_s = 0
        calls = []

        def call(sub, p2, p3, p4, p5, payload):
            calls.append(sub)
            if sub == transport.SUBMIT:
                return 0x2001, b""
            if sub == transport.FETCH:
                return 0x2001, fetch_frame(2)
            return 0x2001, b""

        tx.call = call
        with self.assertRaises(RuntimeError):
            tx.rpc({"jsonrpc": "2.0", "id": 1, "method": "ping"})
        self.assertIn(transport.CANCEL, calls)
        self.assertEqual(calls[-1], transport.ACK, calls)

    def test_abandon_does_not_wait_the_full_fetch_budget(self):
        tx = UsbTransport.__new__(UsbTransport)
        tx.req = 5
        tx.broken = False
        tx.fetch_wait_s = 0
        tx.abandon_wait_s = 0.05
        calls = []

        def call(sub, p2, p3, p4, p5, payload):
            calls.append(sub)
            if sub == transport.SUBMIT:
                return 0x2001, b""
            if sub == transport.FETCH:
                return 0x2001, fetch_frame(0)
            return 0x2001, b""

        tx.call = call
        started = time.monotonic()
        with self.assertRaises(RuntimeError):
            tx.rpc({"jsonrpc": "2.0", "id": 1, "method": "ping"})
        self.assertLess(time.monotonic() - started, 1.0)
        self.assertIn(transport.CANCEL, calls)
        self.assertEqual(calls[-1], transport.ACK, calls)


class BulkRetryTests(unittest.TestCase):
    def test_chunk_retries_back_off_and_reset(self):
        for cls in (transport.SimTransport, UsbTransport):
            with self.subTest(cls=cls), patch.object(transport.time, "sleep") as sleep:
                tx = object.__new__(cls)
                busy = (0x2019, b"")
                tx.call = Mock(side_effect=[busy] * 5 + [(0x2001, b"abc"), busy, (0x2001, b"")])
                self.assertEqual(tx.bulk_read(9, 17, 3), b"abc")
                tx.bulk_write(9, 20, b"def")
                self.assertEqual([c.args[0] for c in sleep.call_args_list],
                                 [0.003, 0.006, 0.012, 0.020, 0.020, 0.003])
                calls = [c.args for c in tx.call.call_args_list]
                self.assertEqual(calls[:6], [(transport.BULK_READ, 9, 17, 0, 3, b"")] * 6)
                self.assertEqual(calls[6:], [(transport.BULK_WRITE, 9, 20, 0, 3, b"def")] * 2)


if __name__ == "__main__":
    unittest.main()
