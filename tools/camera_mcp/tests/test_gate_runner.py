#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import gate_runner  # noqa: E402


class GateRunnerFakeTests(unittest.TestCase):
    def run_gates(self, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "gates.json"
            proc = subprocess.run([sys.executable, str(ROOT / "gate_runner.py"), "--backend", "fake",
                                   "--json", str(out), *extra], capture_output=True, text=True, timeout=300)
            return proc, json.loads(out.read_text())

    def test_all_gates_on_fake_are_labelled_fake(self):
        proc, report = self.run_gates("--gates", "all")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertEqual(set(report["gates"]), set(gate_runner.GATES))
        for gid, gate in report["gates"].items():
            self.assertTrue(gate["result"].startswith("fake-"), gid)
            self.assertTrue(gate["steps"], gid)
            self.assertFalse([s for s in gate["steps"] if not s["ok"]], gid)
        self.assertIn("not hardware", report["note"])

    def test_unsupported_lv_jpeg_blocks_h08_instead_of_passing(self):
        _, report = self.run_gates("--gates", "H08")
        gate = report["gates"]["H08"]
        self.assertEqual(gate["result"], "fake-blocked")
        self.assertTrue(any("JPEG" in b for b in gate["blocked"]))

    def test_wrong_key_and_reboot_are_not_claimed_on_fake(self):
        _, report = self.run_gates("--gates", "H14,H11")
        steps = [s["step"] for s in report["gates"]["H14"]["steps"]]
        self.assertFalse(any("wrong-key" in s for s in steps))
        self.assertTrue(report["gates"]["H14"]["notes"])
        self.assertIn("reboot readback not exercised on fake", report["gates"]["H11"]["notes"])
        h11 = [s["step"] for s in report["gates"]["H11"]["steps"]]
        self.assertIn("module.autoload restored", h11)

    def test_gates_list_operator_checks(self):
        _, report = self.run_gates("--gates", "H04,H06,H15")
        for gid in ("H04", "H06", "H15"):
            self.assertTrue(report["gates"][gid]["manual"], gid)

    def test_movie_format_alternates_stay_in_rate_family(self):
        self.assertEqual(gate_runner.alternates("movie_format", "4k-25-mjpeg"), ["fhd-25-all-i"])
        self.assertEqual(gate_runner.alternates("movie_format", "fhd-29.97-all-i"), ["fhd-29.97-ipb"])
        self.assertEqual(gate_runner.alternates("movie_format", "fhd-50-ipb"), ["fhd-50-all-i"])
        self.assertEqual(gate_runner.alternates("movie_format", "raw:14,0,2997,15,0,3,0,0"), [])

    def test_movie_ready_needs_movie_lv_or_stills_without_lv(self):
        class Stub:
            def __init__(self, mode, lv):
                self.state = {"mode": mode, "liveview": lv}

            def tool(self, name, args):
                return True, self.state, None

        self.assertTrue(gate_runner.movie_ready(Stub("video", "on"))[0])
        self.assertTrue(gate_runner.movie_ready(Stub("photo", "off"))[0])
        self.assertFalse(gate_runner.movie_ready(Stub("photo", "on"))[0])
        self.assertFalse(gate_runner.movie_ready(Stub("video", "off"))[0])

    def test_h04_skips_movie_format_in_stills_live_view(self):
        class Stub:
            def tool(self, name, args):
                if name == "canon_settings_list":
                    return True, {"settings": [{"key": "movie_format", "writable": True}]}, None
                if name == "camera_state":
                    return True, {"mode": "photo", "liveview": "on"}, None
                if name == "canon_settings_get":
                    vals = [{"value": "4k-25-mjpeg"}] if args["keys"] == ["movie_format"] else []
                    return True, {"values": vals, "revision": 1}, None
                return False, None, {"code": "UNSUPPORTED"}

        gate = gate_runner.gate_h04(Stub()).result("usb")
        self.assertNotIn("movie_format", gate["metrics"]["writable"])
        self.assertTrue(any("movie_format" in x for x in gate["metrics"]["skipped"]))

    def test_h04_movie_format_raw_skip_and_busy_restore(self):
        class Stub:
            def __init__(self, value, busy):
                self.value, self.busy, self.sets = value, busy, []

            def tool(self, name, args):
                if name == "canon_settings_list":
                    return True, {"settings": [{"key": "movie_format", "writable": True}]}, None
                if name == "camera_state":
                    return True, {"mode": "video", "liveview": "on"}, None
                if name == "canon_settings_get":
                    vals = [{"value": self.value}] if args["keys"] == ["movie_format"] else []
                    return True, {"values": vals, "revision": 1}, None
                if name == "canon_settings_set" and args["key"] == "movie_format":
                    self.sets.append(args["value"])
                    if args["value"].startswith("hd-"):
                        return False, None, {"code": "INVALID_ARGUMENT", "outcome": "not_applied"}
                    if self.busy and args["value"] == "4k-25-mjpeg":
                        self.busy -= 1
                        return False, None, {"code": "BUSY", "outcome": "not_applied"}
                    self.value = args["value"]
                    return True, {"confirmation": "confirmed"}, None
                return False, None, {"code": "UNSUPPORTED"}

        raw = Stub("raw:14,0,2500,12,0,4,0,0", 0)
        gate = gate_runner.gate_h04(raw).result("usb")
        self.assertTrue(any("no tested alternate" in x for x in gate["metrics"]["skipped"]))
        self.assertEqual(raw.sets, ["hd-119.88-all-i"])

        busy = Stub("4k-25-mjpeg", 2)
        with mock.patch.object(gate_runner.time, "sleep"):
            gate_runner.gate_h04(busy)
        self.assertEqual(busy.value, "4k-25-mjpeg")
        self.assertEqual(busy.sets.count("4k-25-mjpeg"), 3)

    def test_movie_check_changes_only_movie_format_and_restores(self):
        env = dict(os.environ, CAMERA_MCP_APPROVE="1", CAMERA_MCP_TEST="1")
        with tempfile.TemporaryDirectory() as tmp:
            env["CAMERA_MCP_ARTIFACTS"] = tmp
            s = gate_runner.Session("fake", None, "control", env)
            try:
                iso = gate_runner.canon_get(s, "iso")
                stills = gate_runner.movie_check(s, "fhd-25-all-i").result("fake")
                self.assertEqual(stills["result"], "fake-pass", stills)
                self.assertEqual(stills["metrics"]["restored"], stills["metrics"]["original"])
                self.assertEqual(gate_runner.canon_get(s, "iso"), iso)
                s.tool("camera_mode_set", {"mode": "video"})
                no_lv = gate_runner.movie_check(s, "fhd-25-all-i").result("fake")
                self.assertEqual(no_lv["result"], "fake-fail")
                s.tool("liveview_enable", {})
                movie = gate_runner.movie_check(s, "fhd-25-all-i").result("fake")
                self.assertEqual(movie["result"], "fake-pass", movie)
            finally:
                s.close()

    def test_h03_removes_scratch_files_when_a_step_raises(self):
        env = dict(os.environ, CAMERA_MCP_APPROVE="1", CAMERA_MCP_TEST="1")
        with tempfile.TemporaryDirectory() as tmp:
            env["CAMERA_MCP_ARTIFACTS"] = tmp
            s = gate_runner.Session("fake", None, "destructive", env)
            try:
                with mock.patch.object(gate_runner, "file_digest", side_effect=RuntimeError("lost camera")):
                    with self.assertRaises(RuntimeError):
                        gate_runner.gate_h03(s, env, "sd", "GT1")
                for path in ("/MCPGATE/GT1/A.BIN", "/MCPGATE/GT1", "/MCPGATE"):
                    ok, _, err = s.tool("fs_stat", {"volume": "sd", "path": path})
                    self.assertFalse(ok, path)
                    self.assertEqual(gate_runner.code(err), "NOT_FOUND", path)
            finally:
                s.close()

    def test_usb_requires_path(self):
        proc = subprocess.run([sys.executable, str(ROOT / "gate_runner.py"), "--backend", "usb"],
                              capture_output=True, text=True, timeout=30)
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("--path", proc.stderr)

    def test_failed_step_beats_blocked_and_fake_prefix(self):
        g = gate_runner.Gate("HX")
        g.check("a", True)
        g.block("missing primitive")
        self.assertEqual(g.result("usb")["result"], "blocked")
        g.check("b", False)
        self.assertEqual(g.result("usb")["result"], "fail")
        self.assertEqual(g.result("fake")["result"], "fake-fail")
        self.assertEqual(gate_runner.Gate("HY").result("usb")["result"], "fail")


if __name__ == "__main__":
    unittest.main()
