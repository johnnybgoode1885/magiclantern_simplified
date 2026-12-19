#!/usr/bin/env python3
import json
import struct
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SIM = ROOT.parents[1] / "modules" / "mcp_usb" / "tests" / "mcp_sim"


class VectorTests(unittest.TestCase):
    def call(self, proc, sub, p2, p3, p4, p5, payload=b""):
        hdr = struct.pack("<IIIIIII", sub, p2, p3, p4, p5, 0, len(payload))
        proc.stdin.write(hdr + payload)
        proc.stdin.flush()
        rc, n = struct.unpack("<II", proc.stdout.read(8))
        data = proc.stdout.read(n) if n else b""
        return rc, data

    def test_hello_and_fetch_frame(self):
        proc = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            rc, hello = self.call(proc, 0, 1, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            doc = json.loads(hello.decode())
            self.assertEqual(doc["magic"], "MLMP")
            self.assertEqual(doc["platform"], "5D4.133")
            msg = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "ping"}, separators=(",", ":")).encode()
            rc, _ = self.call(proc, 1, 9, len(msg), 0, 0, msg)
            self.assertEqual(rc, 0x2001)
            rc, frame = self.call(proc, 2, 9, 0, 4096, 0)
            self.assertEqual(rc, 0x2001)
            self.assertEqual(frame[:4], b"MLMP")
            major, minor = struct.unpack_from("<HH", frame, 4)
            self.assertEqual((major, minor), (1, 0))
            state, total, offset, plen = struct.unpack_from("<IIII", frame, 8)
            self.assertEqual(state, 1)
            self.assertEqual(offset, 0)
            self.assertEqual(len(frame), 24 + plen)
            self.assertIn(b"result", frame[24:24 + plen])
            rc, _ = self.call(proc, 3, 9, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
        finally:
            if proc.stdin:
                proc.stdin.close()
            if proc.stdout:
                proc.stdout.close()
            proc.kill()
            proc.wait(timeout=2)

    def test_hello_vector_file(self):
        vec = json.loads((ROOT / "protocol" / "test_vectors" / "hello.json").read_text())
        self.assertEqual(vec["hello_magic"], "MLMP")
        self.assertEqual(vec["frame_header_bytes"], 24)
        self.assertEqual(vec["encoding"], "little-endian")
        raw = bytes.fromhex(vec["sim_envelope_hex"])
        self.assertEqual(struct.unpack("<IIIIIII", raw), (0, 1, 0, 0, 0, 0, 0))

    def test_submit_fetch_ack_vector_file(self):
        vec = json.loads((ROOT / "protocol" / "test_vectors" / "submit_fetch.json").read_text())
        self.assertEqual(vec["submit"]["subcommand"], 1)
        self.assertEqual(vec["ack"]["subcommand"], 3)
        self.assertEqual(vec["fetch_header"]["magic"], "MLMP")
        pending = bytes.fromhex(vec["fetch_header"]["pending_hex"])
        self.assertEqual(pending[:4], b"MLMP")
        major, minor, state, total, offset, plen = struct.unpack_from("<HHIIII", pending, 4)
        self.assertEqual((major, minor, state, total, offset, plen), (1, 0, 0, 0, 0, 0))
        proc = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            rc, _ = self.call(proc, 0, 1, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            msg = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "ping"}, separators=(",", ":")).encode()
            rc, _ = self.call(proc, 1, 9, len(msg), 0, 0, msg)
            self.assertEqual(rc, 0x2001)
            rc, frame = self.call(proc, 2, 9, 0, 4096, 0)
            self.assertEqual(rc, 0x2001)
            self.assertEqual(frame[:4], b"MLMP")
            major, minor = struct.unpack_from("<HH", frame, 4)
            self.assertEqual((major, minor), (1, 0))
            self.assertEqual(len(frame) >= 24, True)
        finally:
            if proc.stdin:
                proc.stdin.close()
            if proc.stdout:
                proc.stdout.close()
            proc.kill()
            proc.wait(timeout=2)

    def test_events_cancel_vector_file(self):
        vec = json.loads((ROOT / "protocol" / "test_vectors" / "events_cancel.json").read_text())
        self.assertEqual(vec["poll_events"]["subcommand"], 6)
        self.assertEqual(vec["cancel"]["subcommand"], 7)
        self.assertEqual(vec["goodbye"]["subcommand"], 8)
        raw = bytes.fromhex(vec["cancel_envelope_hex"])
        self.assertEqual(struct.unpack("<IIIIIII", raw)[:5], (7, 11, 0, 0, 0))

    def test_bulk_vector_file(self):
        vec = json.loads((ROOT / "protocol" / "test_vectors" / "bulk.json").read_text())
        self.assertEqual(vec["bulk_write"]["subcommand"], 4)
        self.assertEqual(vec["bulk_read"]["subcommand"], 5)
        self.assertEqual(vec["bulk_write"]["params"], ["handle", "offset_lo", "offset_hi", "length"])
        self.assertEqual(vec["bulk_read"]["params"], ["handle", "offset_lo", "offset_hi", "length"])
        ex = vec["bulk_read_example"]
        raw = bytes.fromhex(ex["sim_envelope_hex"])
        self.assertEqual(
            struct.unpack("<IIIIIII", raw),
            (5, ex["handle"], ex["offset_lo"], ex["offset_hi"], ex["length"], 0, 0),
        )

    def test_poll_events_and_cancel_roundtrip(self):
        proc = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            rc, hello = self.call(proc, 0, 1, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            self.assertIn(b"camera_unix_time", hello)
            msg = json.dumps(
                {
                    "jsonrpc": "2.0",
                    "id": 2,
                    "method": "tools/call",
                    "params": {"name": "events_poll", "arguments": {"cursor": "0", "limit": 8}},
                },
                separators=(",", ":"),
            ).encode()
            rc, _ = self.call(proc, 1, 11, len(msg), 0, 0, msg)
            self.assertEqual(rc, 0x2001)
            rc, frame = self.call(proc, 2, 11, 0, 4096, 0)
            self.assertEqual(rc, 0x2001)
            self.assertEqual(frame[:4], b"MLMP")
            rc, _ = self.call(proc, 3, 11, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            # Cancel after ACK has no pending slot; PARAM is honest.
            rc, _ = self.call(proc, 7, 11, 0, 0, 0)
            self.assertIn(rc, (0x2001, 0x2006))
            msg2 = json.dumps(
                {
                    "jsonrpc": "2.0",
                    "id": 3,
                    "method": "tools/call",
                    "params": {"name": "camera_info", "arguments": {}},
                },
                separators=(",", ":"),
            ).encode()
            rc, _ = self.call(proc, 1, 12, len(msg2), 0, 0, msg2)
            self.assertEqual(rc, 0x2001)
            rc, _ = self.call(proc, 7, 12, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            rc, _ = self.call(proc, 8, 0, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
        finally:
            if proc.stdin:
                proc.stdin.close()
            if proc.stdout:
                proc.stdout.close()
            proc.kill()
            proc.wait(timeout=2)


if __name__ == "__main__":
    unittest.main()
