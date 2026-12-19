#!/usr/bin/env python3
import json
import os
import random
import struct
import subprocess
import sys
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
    if len(rh) != 8:
        raise RuntimeError("simulator closed")
    rc, n = struct.unpack("<II", rh)
    data = proc.stdout.read(n) if n else b""
    return rc, data


class FuzzTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # The fake backend runs the simulator; build it before any test here.
        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim"])

    def test_random_submit_payloads_do_not_crash_simulator(self):
        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim"])
        proc = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        rng = random.Random(0x5D4)
        try:
            rc, hello = call(proc, 0, 1, 0, 0, 0)
            self.assertEqual(rc, 0x2001)
            self.assertIn(b"MLMP", hello)
            for i in range(40):
                n = rng.randint(1, 64)
                payload = bytes(rng.randrange(256) for _ in range(n))
                rc, _ = call(proc, 1, 100 + i, n, 0, 0, payload)
                if rc == 0x2001:
                    call(proc, 2, 100 + i, 0, 256, 0)
                    call(proc, 3, 100 + i, 0, 0, 0)
            rc, _ = call(proc, 1, 200, 4, 0, 0, b'{"jsonrpc":"2.0","id":1,"method":"ping"}'[:4])
            self.assertIn(rc, (0x2001, 0x2002, 0x2006))
            ping = b'{"jsonrpc":"2.0","id":9,"method":"ping"}'
            rc, _ = call(proc, 1, 201, len(ping), 0, 0, ping)
            self.assertEqual(rc, 0x2001)
        finally:
            proc.kill()
            proc.wait(timeout=2)

    def test_host_rejects_truncated_and_random_lines(self):
        env = os.environ.copy()
        env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
        blob = "\n".join([
            "{",
            json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}}),
            json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}),
            "not-json",
            json.dumps({"jsonrpc": "2.0", "id": 2, "method": "ping"}),
        ]) + "\n"
        proc = subprocess.run(
            [sys.executable, str(ROOT / "camera-mcp"), "--backend", "fake", "--profile", "read-only"],
            input=blob,
            text=True,
            capture_output=True,
            env=env,
            cwd=str(ROOT),
            timeout=20,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        lines = [json.loads(x) for x in proc.stdout.splitlines() if x.strip()]
        self.assertEqual(lines[0]["error"]["code"], -32700)
        self.assertEqual(lines[-1]["result"], {})


if __name__ == "__main__":
    unittest.main()
