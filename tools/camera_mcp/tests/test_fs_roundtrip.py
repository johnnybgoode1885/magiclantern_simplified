#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SIM_DIR = ROOT.parents[1] / "modules" / "mcp_usb" / "tests"


def run_mcp(messages, profile="debug-ram"):
    env = os.environ.copy()
    env["CAMERA_MCP_APPROVE"] = "1"
    env["CAMERA_MCP_TEST"] = "1"
    env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
    proc = subprocess.run(
        [sys.executable, str(ROOT / "camera-mcp"), "--backend", "fake", "--profile", profile],
        input="".join(json.dumps(m) + "\n" for m in messages),
        text=True,
        capture_output=True,
        env=env,
        cwd=str(ROOT),
        timeout=20,
    )
    lines = [json.loads(x) for x in proc.stdout.splitlines() if x.strip()]
    return proc, lines


class RoundtripTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # The fake backend runs the simulator binary; build it first.
        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim"])

    def test_fs_read_and_download(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_read", "arguments": {"volume": "sd", "path": "/DCIM/README.TXT"}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        text = json.dumps(lines[1])
        self.assertIn("object_id", text)
        self.assertIn("fake volume", text)
        object_id = lines[1]["result"]["structuredContent"]["result"]["object_id"]
        proc2, lines2 = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_read", "arguments": {"volume": "sd", "path": "/DCIM/README.TXT"}}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "artifact_download", "arguments": {"object_id": object_id}}},
        ])
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        self.assertIn("artifact_id", json.dumps(lines2[2]))

    def test_unknown_field_rejected(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "camera_info", "arguments": {"nope": 1}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(lines[1]["result"]["isError"])
        self.assertIn("unknown input field", json.dumps(lines[1]))

    def test_ram_alloc_with_grant(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "ram_alloc", "arguments": {"size": 32, "zero": True}}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "ram_list", "arguments": {}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("ram-", json.dumps(lines[1]))
        self.assertIn("objects", json.dumps(lines[2]))


if __name__ == "__main__":
    unittest.main()
