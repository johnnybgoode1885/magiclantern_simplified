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


if __name__ == "__main__":
    unittest.main()
