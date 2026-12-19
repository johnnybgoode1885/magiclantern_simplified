#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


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


class RegressionTests(unittest.TestCase):
    def test_nested_patch_ranges_accepted(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_stat", "arguments": {"volume": "sd", "path": "/DCIM/README.TXT"}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        etag = lines[1]["result"]["structuredContent"]["result"]["etag"]
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_write_begin", "arguments": {
                "volume": "sd",
                "path": "/DCIM/README.TXT",
                "mode": "patch",
                "size": "1",
                "expected_etag": etag,
                "ranges": [{"offset": "0", "length": "1"}],
            }}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        text = json.dumps(lines[1])
        self.assertNotIn("field must be", text)
        self.assertFalse(lines[1]["result"]["isError"], lines[1])

    def test_trailing_space_path_rejected(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_stat", "arguments": {"volume": "sd", "path": "/DCIM/README.TXT "}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(lines[1]["result"]["isError"])
        self.assertIn("trailing space or dot", json.dumps(lines[1]))

    def test_profile_denial_is_permission_denied(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_delete", "arguments": {
                "volume": "sd", "path": "/DCIM/README.TXT", "expected_etag": "e0-0-0",
            }}},
        ], profile="read-only")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(lines[1]["result"]["isError"])
        self.assertIn("PERMISSION_DENIED", json.dumps(lines[1]))

    def test_malformed_cancel_does_not_hang(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": ["x"]},
            {"jsonrpc": "2.0", "id": 2, "method": "ping"},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(lines[-1]["result"], {})

    def test_persist_setting_gets_grant(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "ml_settings_set", "arguments": {
                "key": "module.autoload", "value": 1, "persist": True,
            }}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        text = json.dumps(lines[1])
        self.assertNotIn("privileged mutation requires operator grant", text)

    def test_ram_upload_status(self):
        env = os.environ.copy()
        env["CAMERA_MCP_APPROVE"] = "1"
        env["CAMERA_MCP_TEST"] = "1"
        env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
        proc = subprocess.Popen(
            [sys.executable, str(ROOT / "camera-mcp"), "--backend", "fake", "--profile", "debug-ram"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
            cwd=str(ROOT),
        )
        assert proc.stdin and proc.stdout
        for msg in [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "ram_alloc", "arguments": {"size": 32, "zero": True}}},
        ]:
            proc.stdin.write(json.dumps(msg) + "\n")
        proc.stdin.flush()
        json.loads(proc.stdout.readline())
        alloc = json.loads(proc.stdout.readline())
        self.assertFalse(alloc["result"]["isError"], alloc)
        object_id = alloc["result"]["structuredContent"]["result"]["object_id"]
        proc.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "ram_write_begin", "arguments": {
            "object_id": object_id, "offset": 0, "length": 4,
        }}}) + "\n")
        proc.stdin.flush()
        begin = json.loads(proc.stdout.readline())
        self.assertFalse(begin["result"]["isError"], begin)
        upload_id = begin["result"]["structuredContent"]["result"]["upload_id"]
        proc.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "fs_write_status", "arguments": {"upload_id": upload_id}}}) + "\n")
        proc.stdin.flush()
        status = json.loads(proc.stdout.readline())
        proc.stdin.close()
        proc.wait(timeout=20)
        self.assertEqual(proc.returncode, 0, proc.stderr.read() if proc.stderr else "")
        self.assertFalse(status["result"]["isError"], status)
        self.assertEqual(status["result"]["structuredContent"]["result"]["received"], 0)

    def test_host_schema_rejects_long_artifact_and_read_length(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "artifact_info", "arguments": {"artifact_id": "a" * 65}}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "fs_read", "arguments": {"volume": "sd", "path": "/DCIM/README.TXT", "length": 300}}},
            {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "artifact_info", "arguments": {"artifact_id": "ab" * 32, "nope": 1}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(lines[1]["result"]["isError"])
        self.assertIn("string exceeds maxLength", json.dumps(lines[1]))
        self.assertTrue(lines[2]["result"]["isError"])
        self.assertIn("integer above maximum", json.dumps(lines[2]))
        self.assertTrue(lines[3]["result"]["isError"])
        self.assertIn("unknown input field", json.dumps(lines[3]))


if __name__ == "__main__":
    unittest.main()
