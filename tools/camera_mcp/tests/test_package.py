#!/usr/bin/env python3
"""Signed packages: the PC tool against the camera code. Every key here is made for the test."""
import json
import os
import secrets
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SIM_DIR = ROOT.parents[1] / "modules" / "mcp_usb" / "tests"
sys.path.insert(0, str(ROOT))

from camera_mcp.hmacgrant import digest_args, make_grant  # noqa: E402
from camera_mcp.package import build  # noqa: E402
from camera_mcp.transport import SimTransport  # noqa: E402

BUILD = "host-sim"
ELF = b"\x7fELF\x01\x01\x01" + bytes(100)
CORE = bytes(64) + b"2026-01-02 03:04:05 UTC\0" + b"abc123 dev\0" + b"2026-01-02.5D4.133\0"
SYM = b"00001040 build_date\n00001058 build_id\n00001063 build_version\n"


class BuildTests(unittest.TestCase):
    def make(self, files, boot="boot", ident=BUILD):
        package = build(files, boot, ident, secrets.token_bytes(32))
        size = int.from_bytes(package[6:10], "little")
        return json.loads(package[10:10 + size])

    def test_kinds_and_order(self):
        self.assertEqual(self.make({"lua.mo": ELF})["kind"], "module")
        self.assertEqual(self.make({"rawprobe.mo": ELF})["kind"], "probe")
        core = self.make({"autoexec.bin": CORE, "5D4_133.sym": SYM})
        self.assertEqual((core["kind"], core["to_build_id"]), ("core", "abc123 dev"))
        bundle = self.make({"autoexec.bin": CORE, "lua.mo": ELF, "5D4_133.sym": SYM})
        self.assertEqual([entry["path"] for entry in bundle["files"]],
                         ["ML/MODULES/5D4_133.SYM", "ML/MODULES/LUA.MO", "AUTOEXEC.BIN"])

    def test_refusals(self):
        for files in ({"autoexec.bin": CORE}, {"5D4_133.sym": SYM}, {"rawprobe.mo": ELF, "lua.mo": ELF},
                      {"lua.mo": b"text"}, {"far_too_long.mo": ELF}, {"lua.mo": ELF + bytes(512 * 1024)},
                      {"autoexec.bin": CORE, "5D4_133.sym": SYM.replace(b"1058", b"1059").replace(b"1040", b"1044")}):
            with self.assertRaises(ValueError):
                self.make(files)
        with self.assertRaises(ValueError):
            self.make({"lua.mo": ELF}, ident="*")

    def test_command_line_never_shows_the_key(self):
        key = secrets.token_bytes(32)
        with tempfile.TemporaryDirectory() as tmp:
            keyfile, module, out = Path(tmp) / "key", Path(tmp) / "lua.mo", Path(tmp) / "out.mlpk"
            keyfile.write_bytes(key)
            module.write_bytes(ELF)
            command = [sys.executable, "-m", "camera_mcp.package", "--boot-id", "b", "--build-id", BUILD, "-o", str(out), str(module)]
            env = {**os.environ, "CAMERA_MCP_GRANT_KEY_FILE": str(keyfile)}
            good = subprocess.run(command, cwd=ROOT, env=env, capture_output=True)
            self.assertEqual(good.returncode, 0, good.stderr)
            for data in (good.stdout, good.stderr, out.read_bytes()):
                self.assertNotIn(key, data)
                self.assertNotIn(key.hex().encode(), data)
            self.assertEqual(subprocess.run(command, cwd=ROOT, env=env, capture_output=True).returncode, 1)
            env.pop("CAMERA_MCP_GRANT_KEY_FILE")
            out.unlink()
            self.assertEqual(subprocess.run(command, cwd=ROOT, env=env, capture_output=True).returncode, 1)
            self.assertFalse(out.exists())


class CameraTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.check_call(["make", "-s", "-C", str(SIM_DIR), "mcp_sim"])

    def setUp(self):
        self.tx = SimTransport()
        self.addCleanup(self.tx.close)
        self.hello = self.tx.connect()
        self.op = 0

    def call(self, name, args):
        self.op += 1
        grant = make_grant(self.hello["boot_id"], self.hello["lease_id"], f"op-{self.op}", name,
                           digest_args(json.dumps(args, separators=(",", ":")).encode()),
                           int(self.hello.get("challenge", 0)), 4, key=self.tx.grant_key,
                           now=self.hello.get("camera_unix_time"))
        reply = self.tx.rpc({"jsonrpc": "2.0", "id": self.op, "method": "tools/call", "params": {
            "name": name, "arguments": args, "_mcp": {"op_id": f"op-{self.op}", "profile": 4, "grant": grant}}})
        body = reply["result"]["structuredContent"]
        return body.get("result") or body["error"]

    def send(self, kind, package):
        begun = self.call("ml_update_begin", {"kind": kind, "manifest": {"total_bytes": str(len(package))}})
        for offset in range(0, len(package), 4096):
            self.tx.bulk_write(begun["bulk_handle"], offset, package[offset:offset + 4096])
        return begun["update_id"], self.call("ml_update_verify", {"update_id": begun["update_id"]})

    def package(self, files, key=None):
        return build(files, self.hello["boot_id"], BUILD, key or self.tx.grant_key)

    def test_module_install(self):
        module = ELF + bytes(range(256)) * 300
        ident, plan = self.send("module", self.package({"zebra.mo": module, "lua.mo": ELF}))
        self.assertIn("plan_digest", plan)
        done = self.call("ml_update_commit", {"update_id": ident, "plan_digest": plan["plan_digest"]})
        self.assertEqual(done["state"], "INSTALLED_PENDING_BOOT")
        stat = self.call("fs_stat", {"volume": "sd", "path": "/ML/MODULES/ZEBRA.MO"})
        self.assertEqual(int(stat["size"]), len(module))

    def test_core_pair_install(self):
        ident, plan = self.send("core", self.package({"autoexec.bin": CORE, "5D4_133.sym": SYM}))
        done = self.call("ml_update_commit", {"update_id": ident, "plan_digest": plan["plan_digest"]})
        self.assertTrue(done["installed"])

    def test_probe_loads_once(self):
        package = self.package({"rawprobe.mo": ELF})
        ident, plan = self.send("probe", package)
        self.assertTrue(self.call("ml_probe_load", {"update_id": ident, "plan_digest": plan["plan_digest"]})["loaded"])
        self.assertIn("already used", self.send("probe", package)[1]["message"])

    def test_wrong_key_is_rejected(self):
        self.assertEqual(self.send("module", self.package({"lua.mo": ELF}, secrets.token_bytes(32)))[1]["message"],
                         "package signature mismatch")


if __name__ == "__main__":
    unittest.main()
