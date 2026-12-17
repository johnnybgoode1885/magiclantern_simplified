#!/usr/bin/env python3
import struct
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ML = ROOT.parents[1]
SIM_DIR = ML / "modules" / "mcp_usb" / "tests"
SIM = SIM_DIR / "mcp_sim"


def call(proc, sub, p2, p3, p4, p5, payload=b""):
    hdr = struct.pack("<IIIIIII", sub, p2, p3, p4, p5, 0, len(payload))
    proc.stdin.write(hdr + payload)
    proc.stdin.flush()
    rh = proc.stdout.read(8)
    rc, n = struct.unpack("<II", rh)
    data = proc.stdout.read(n) if n else b""
    return rc, data


class WireMalformedTests(unittest.TestCase):
    def test_oversized_submit_and_reuse(self):
        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim"])
        proc = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        try:
            rc, hello = call(proc, 0, 1, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            self.assertIn(b"MLMP", hello)
            rc, _ = call(proc, 1, 7, 20000, 0, 0, b"x" * 20000)
            self.assertNotEqual(rc, 0x2001)
            msg = b'{"jsonrpc":"2.0","id":1,"method":"ping"}'
            rc, _ = call(proc, 1, 7, len(msg), 0, 0, msg)
            self.assertEqual(rc, 0x2001)
            rc, frame = call(proc, 2, 7, 0, 4096, 0)
            self.assertEqual(rc, 0x2001)
            self.assertEqual(frame[:4], b"MLMP")
            rc, _ = call(proc, 3, 7, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            rc, _ = call(proc, 1, 7, len(msg), 0, 0, msg)
            self.assertNotEqual(rc, 0x2001)
            rc, _ = call(proc, 2, 7, 999999, 16, 0)
            self.assertNotEqual(rc, 0x2001)
        finally:
            proc.kill()
            proc.wait(timeout=2)


if __name__ == "__main__":
    unittest.main()
