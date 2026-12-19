#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ML = ROOT.parents[1]
SIM_DIR = ML / "modules" / "mcp_usb" / "tests"


def run_mcp(messages, profile="debug-ram", approve=True):
    env = os.environ.copy()
    env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
    env["CAMERA_MCP_TEST"] = "1"
    if approve:
        env["CAMERA_MCP_APPROVE"] = "1"
    else:
        env.pop("CAMERA_MCP_APPROVE", None)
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


class McpTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim", "test_core"])

    def test_initialize_and_list(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
            {"jsonrpc": "2.0", "id": 3, "method": "ping"},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(lines[0]["result"]["protocolVersion"], "2025-11-25")
        self.assertTrue(lines[1]["result"]["tools"])
        self.assertEqual(lines[2]["result"], {})
        self.assertNotIn("camera_info", proc.stderr)

    def test_camera_info(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "camera_info", "arguments": {}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        text = json.dumps(lines[1])
        self.assertIn("5D4", text)

    def test_approval_required(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_mkdir", "arguments": {"volume": "sd", "path": "/TMP"}}},
        ], profile="control", approve=False)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(lines[1]["result"]["isError"])
        self.assertIn("APPROVAL_REQUIRED", json.dumps(lines[1]))

    def test_stdout_purity(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
        ])
        for line in proc.stdout.splitlines():
            json.loads(line)

    def test_negotiates_2025_06_18(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(lines[0]["result"]["protocolVersion"], "2025-06-18")

    def test_unknown_version_falls_back(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2099-01-01", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(lines[0]["result"]["protocolVersion"], "2025-11-25")

    def test_schema_count(self):
        schema = json.loads((ROOT / "protocol" / "tools.schema.json").read_text())
        self.assertGreaterEqual(len(schema["tools"]), 100)
        names = [t["name"] for t in schema["tools"]]
        self.assertEqual(len(names), len(set(names)))
        for t in schema["tools"]:
            self.assertEqual(t["inputSchema"]["additionalProperties"], False)
        by_name = {t["name"]: t for t in schema["tools"]}
        self.assertEqual(by_name["artifact_info"]["inputSchema"]["properties"]["artifact_id"]["maxLength"], 64)
        self.assertEqual(by_name["fs_read"]["inputSchema"]["properties"]["length"]["maximum"], 256)


if __name__ == "__main__":
    unittest.main()
