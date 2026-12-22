#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import unittest
from unittest import mock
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


def approve_on_pty(answer: bytes):
    """Run approve() with a pseudo-terminal as /dev/tty and type answer at the prompt."""
    import pty
    pid, fd = pty.fork()
    if pid == 0:
        sys.path.insert(0, str(ROOT))
        from camera_mcp.approval import approve
        ok = approve("canon_settings_set", {"key": "iso", "value": "200"}, "control", 1, {}, "usb")
        os.write(1, b"RESULT=%d\n" % ok)
        os._exit(0)
    buf = b""
    try:
        while b"[y/N]" not in buf and b"RESULT=" not in buf:
            buf += os.read(fd, 1024)
        if b"[y/N]" in buf:
            os.write(fd, answer + b"\n")
        while b"RESULT=" not in buf:
            buf += os.read(fd, 1024)
        while not buf.endswith(b"\n"):
            buf += os.read(fd, 1024)
    except OSError:
        pass
    os.waitpid(pid, 0)
    os.close(fd)
    return buf.decode(errors="replace")


class RegressionTests(unittest.TestCase):
    def test_bulk_chunk_follows_hello_limit(self):
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        from camera_mcp.server import Server
        s = Server.__new__(Server)
        s.hello = {"limits": {"bulk": 65536}}
        self.assertEqual(s._bulk_chunk(), 65536)
        s.hello = {"limits": {"bulk": 1 << 20}}
        self.assertEqual(s._bulk_chunk(), 65536)
        s.hello = {}
        self.assertEqual(s._bulk_chunk(), 4096)
        s.hello = {"limits": {"bulk": "bad"}}
        self.assertEqual(s._bulk_chunk(), 4096)

    @unittest.skipUnless(sys.platform.startswith("linux"), "needs a Linux pty")
    def test_terminal_approval_ignores_typeahead(self):
        import pty
        gate_r, gate_w = os.pipe()
        pid, fd = pty.fork()
        if pid == 0:
            os.close(gate_w)
            sys.path.insert(0, str(ROOT))
            from camera_mcp.approval import approve
            os.read(gate_r, 1)
            ok = approve("fs_delete", {"volume": "sd", "path": "/X"}, "destructive", 2, {}, "usb")
            os.write(1, b"RESULT=%d\n" % ok)
            os._exit(0)
        os.close(gate_r)
        buf = b""
        try:
            os.write(fd, b"y\n")  # typed before the prompt exists
            os.write(gate_w, b"x")
            while b"[y/N]" not in buf and b"RESULT=" not in buf:
                buf += os.read(fd, 1024)
            if b"[y/N]" in buf:
                os.write(fd, b"n\n")
            while b"RESULT=" not in buf or not buf.endswith(b"\n"):
                buf += os.read(fd, 1024)
        except OSError:
            pass
        os.close(gate_w)
        os.waitpid(pid, 0)
        os.close(fd)
        self.assertIn(b"RESULT=0", buf)

    @unittest.skipUnless(sys.platform.startswith("linux"), "needs a Linux pty")
    def test_terminal_approval_prompts_and_reads_answer(self):
        yes = approve_on_pty(b"y")
        self.assertIn("Approve canon_settings_set", yes)
        self.assertIn("RESULT=1", yes)
        self.assertIn("RESULT=0", approve_on_pty(b"n"))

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

    def test_unhashable_cancel_id_keeps_reader_alive(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": [1]}},
            {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": {"a": 1}}},
            {"jsonrpc": "2.0", "id": 2, "method": "ping"},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(lines[-1], {"jsonrpc": "2.0", "id": 2, "result": {}})

    def test_cancel_reaches_queued_call_but_not_finished_one(self):
        proc, lines = run_mcp([
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t", "version": "0"}}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            # id 3 waits in the inbox while id 2 runs on the simulator.
            {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "camera_state", "arguments": {}}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "camera_info", "arguments": {}}},
            {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": 3}},
            # A cancel for an id that never ran must not poison a later call with that id.
            {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": 9}},
            {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "camera_info", "arguments": {}}},
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        by_id = {x["id"]: x for x in lines}
        self.assertFalse(by_id[2]["result"]["isError"], by_id[2])
        self.assertEqual(by_id[3]["result"]["structuredContent"]["error"]["code"], "CANCELLED")
        self.assertFalse(by_id[9]["result"]["isError"], by_id[9])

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

    def test_gui_fake_session_signs_with_simulator_key(self):
        sys.path.insert(0, str(ROOT))
        from gui.session import CameraSession
        env = {"CAMERA_MCP_ARTIFACTS": str(ROOT / "tests" / ".artifacts")}
        with mock.patch.dict(os.environ, env):
            os.environ.pop("CAMERA_MCP_GRANT_KEY_FILE", None)
            s = CameraSession(backend="fake", profile="destructive")
            s.connect()
            try:
                self.assertTrue(s.call_tool("camera_info")["ok"])
                saved = s.call_tool("ml_settings_save")
                self.assertTrue(saved["ok"], saved)
                self.assertFalse(s.call_tool("ml_settings_save", grant=False)["ok"])
            finally:
                s.close()


if __name__ == "__main__":
    unittest.main()
