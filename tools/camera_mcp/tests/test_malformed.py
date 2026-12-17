#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ML = ROOT.parents[1]
SIM = ML / "modules" / "mcp_usb" / "tests" / "mcp_sim"


class MalformedTests(unittest.TestCase):
    def test_non_object_request(self):
        env = os.environ.copy()
        env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
        proc = subprocess.run(
            [sys.executable, str(ROOT / "camera-mcp"), "--backend", "fake", "--profile", "read-only"],
            input="[]\n{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}\n",
            text=True,
            capture_output=True,
            env=env,
            cwd=str(ROOT),
            timeout=20,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        lines = [json.loads(x) for x in proc.stdout.splitlines() if x.strip()]
        self.assertEqual(lines[0]["error"]["code"], -32600)

    def test_call_before_initialize(self):
        env = os.environ.copy()
        env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
        proc = subprocess.run(
            [sys.executable, str(ROOT / "camera-mcp"), "--backend", "fake", "--profile", "read-only"],
            input=json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}) + "\n",
            text=True,
            capture_output=True,
            env=env,
            cwd=str(ROOT),
            timeout=20,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        lines = [json.loads(x) for x in proc.stdout.splitlines() if x.strip()]
        self.assertEqual(lines[0]["error"]["code"], -32002)

    def test_sim_rejects_duplicate_and_truncated(self):
        import struct
        subprocess.check_call(["make", "-C", str(SIM.parent), "mcp_sim"])
        self.assertTrue(SIM.exists())
        proc = subprocess.Popen([str(SIM)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        assert proc.stdin and proc.stdout

        def call(sub, p2, p3, payload):
            hdr = struct.pack("<IIIIIII", sub, p2, p3, 0, 0, 0, len(payload))
            proc.stdin.write(hdr + payload)
            proc.stdin.flush()
            rc, n = struct.unpack("<II", proc.stdout.read(8))
            data = proc.stdout.read(n) if n else b""
            return rc, data

        rc, _ = call(0, 1, 0, b"")
        self.assertEqual(rc, 0x2001)
        dup = b'{"jsonrpc":"2.0","id":1,"method":"ping","params":{"a":1,"a":2}}'
        rc, _ = call(1, 1, len(dup), dup)
        self.assertEqual(rc, 0x2001)
        rc, frame = call(2, 1, 0, b"")
        self.assertEqual(rc, 0x2001)
        self.assertIn(b"duplicate", frame)
        call(3, 1, 0, b"")
        rc, _ = call(1, 2, 1, b"{")
        self.assertEqual(rc, 0x2001)
        rc_bad, _ = call(1, 3, 4, b"{")
        self.assertEqual(rc_bad, 0x2006)
        rc, frame = call(2, 2, 0, b"")
        self.assertEqual(rc, 0x2001)
        self.assertTrue(b"parse" in frame or b"error" in frame)
        proc.kill()
        proc.wait(timeout=2)


if __name__ == "__main__":
    unittest.main()
