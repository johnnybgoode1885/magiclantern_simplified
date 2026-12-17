#!/usr/bin/env python3
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class LargeFileTests(unittest.TestCase):
    def test_upload_commit_and_download_file_larger_than_64kib(self):
        payload = bytes((i * 17) & 0xFF for i in range(70000))
        digest = hashlib.sha256(payload).hexdigest()
        env = os.environ.copy()
        env["CAMERA_MCP_APPROVE"] = "1"
        env["CAMERA_MCP_TEST"] = "1"
        env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
        with tempfile.NamedTemporaryFile(delete=False) as tmp:
            tmp.write(payload)
            src = tmp.name
        try:
            art = subprocess.check_output(
                [sys.executable, str(ROOT / "camera-mcp"), "--register-artifact", src],
                env=env,
                cwd=str(ROOT),
                text=True,
            ).strip()
        finally:
            os.unlink(src)
        messages = [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "fs_write_begin", "arguments": {
                "volume": "sd", "path": "/DCIM/BIG.BIN", "mode": "create", "size": str(len(payload)), "sha256": digest,
            }}},
        ]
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
        for msg in messages:
            proc.stdin.write(json.dumps(msg) + "\n")
        proc.stdin.flush()
        lines = [json.loads(proc.stdout.readline()) for _ in range(2)]
        begin = lines[1]
        self.assertFalse(begin["result"]["isError"], begin)
        upload_id = begin["result"]["structuredContent"]["result"]["upload_id"]
        for msg in [
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "artifact_upload", "arguments": {"artifact_id": art, "upload_id": upload_id}}},
            {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "fs_write_commit", "arguments": {"upload_id": upload_id, "sha256": digest}}},
            {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "fs_stat", "arguments": {"volume": "sd", "path": "/DCIM/BIG.BIN"}}},
            {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "fs_read", "arguments": {"volume": "sd", "path": "/DCIM/BIG.BIN", "offset": "0", "length": 16}}},
        ]:
            proc.stdin.write(json.dumps(msg) + "\n")
            proc.stdin.flush()
            lines.append(json.loads(proc.stdout.readline()))
        object_id = lines[-1]["result"]["structuredContent"]["result"]["object_id"]
        proc.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "artifact_download", "arguments": {"object_id": object_id}}}) + "\n")
        proc.stdin.flush()
        lines.append(json.loads(proc.stdout.readline()))
        proc.stdin.close()
        proc.wait(timeout=20)
        self.assertEqual(proc.returncode, 0, proc.stderr.read() if proc.stderr else "")
        self.assertFalse(lines[2]["result"]["isError"], lines[2])
        self.assertFalse(lines[3]["result"]["isError"], lines[3])
        self.assertEqual(lines[4]["result"]["structuredContent"]["result"]["size"], str(len(payload)))
        downloaded = lines[6]["result"]["structuredContent"]["result"]
        self.assertEqual(downloaded["sha256"], digest)
        self.assertEqual(downloaded["size"], len(payload))


if __name__ == "__main__":
    unittest.main()
