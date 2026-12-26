#!/usr/bin/env python3
"""Scripted procedures for MCP hardware gates H03-H11 and H13-H15.

Run against a body from an operator terminal: risky calls prompt on /dev/tty
and need the on-camera MCP USB write unlock plus CAMERA_MCP_GRANT_KEY_FILE.
The fake backend runs the same steps for CI; its results are labelled
"fake-*" and never count as hardware passes.

Verdicts: pass/fail from automated checks; "blocked" when the firmware
honestly reports a required capability as unsupported; "pending-reboot" for
the first H11 phase. "manual" lists operator checks a gate still needs.

  python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --gates H10,H14 --json OUT
  python3 tools/camera_mcp/gate_runner.py --backend fake --gates all
  python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --movie-format fhd-25-all-i --json OUT
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
GATES = ("H03", "H04", "H05", "H06", "H07", "H08", "H09", "H10", "H11", "H13", "H14", "H15")
PROFILE = {"H03": "destructive", "H04": "control", "H05": "control", "H06": "control", "H07": "control",
           "H08": "control", "H09": "debug-ram", "H10": "read-only", "H11": "destructive", "H13": "destructive",
           "H15": "read-only"}


def arm_local_confirm(name: str) -> None:
    """The body requires 'MCP confirm next' armed by hand for each profile 2+ or overwrite call."""
    prompt = f"Arm 'MCP confirm next' on the camera for {name}, then press Enter: "
    try:
        with open("/dev/tty", "w", encoding="utf-8") as out, open("/dev/tty", encoding="utf-8") as tty:
            out.write(prompt)
            out.flush()
            tty.readline()
    except OSError:
        sys.stderr.write(prompt + "(no terminal; continuing)\n")


class Session:
    def __init__(self, backend: str, path: str | None, profile: str, env: dict):
        cmd = [sys.executable, str(ROOT / "camera-mcp"), "--backend", backend, "--profile", profile]
        if backend == "usb":
            cmd += ["--path", path]
        self.backend = backend
        self.profile = profile
        self.env = env
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, text=True, bufsize=1, env=env)
        self.rid = 0
        self.throttled = 0
        init = self._call("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                                         "clientInfo": {"name": "gate_runner", "version": "1"}})
        if "result" not in init:
            raise RuntimeError(f"initialize failed: {init}")
        self._call("notifications/initialized", notify=True)

    def _call(self, method: str, params: dict | None = None, notify: bool = False) -> dict:
        msg: dict = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        if not notify:
            self.rid += 1
            msg["id"] = self.rid
        assert self.proc.stdin and self.proc.stdout
        self.proc.stdin.write(json.dumps(msg) + "\n")
        self.proc.stdin.flush()
        if notify:
            return {}
        line = self.proc.stdout.readline()
        if not line:
            err = self.proc.stderr.read()[-400:] if self.proc.stderr else ""
            raise RuntimeError(f"camera-mcp closed: {err}")
        return json.loads(line)

    def tool(self, name: str, args: dict) -> tuple[bool, object, dict | None]:
        # Bodies with "MCP confirm each" ON refuse profile 2+ calls until armed; ask only then.
        for attempt in range(2):
            ok, body, err = self._tool(name, args)
            if not (self.backend == "usb" and attempt == 0 and (err or {}).get("code") == "APPROVAL_REQUIRED"
                    and "local confirmation" in str((err or {}).get("message"))):
                break
            arm_local_confirm(name)
        return ok, body, err

    def _tool(self, name: str, args: dict) -> tuple[bool, object, dict | None]:
        # The dispatcher allows 40 calls per second; simulated calls can also hit this limit.
        for _ in range(400):
            reply = self._call("tools/call", {"name": name, "arguments": args})
            if "rate limited" not in str((reply.get("error") or {}).get("message", "")):
                break
            self.throttled += 1
            if self.backend != "fake":
                time.sleep(0.1)
        if "error" in reply:
            return False, None, {"code": "JSONRPC", "message": reply["error"].get("message")}
        sc = (reply.get("result") or {}).get("structuredContent") or {}
        ok = sc.get("ok") is True and not reply["result"].get("isError")
        return ok, sc.get("result"), sc.get("error")

    def available(self, name: str) -> tuple[bool, str | None]:
        cursor = None
        while True:
            args: dict = {"limit": 32}
            if cursor:
                args["cursor"] = cursor
            ok, body, _ = self.tool("camera_capabilities", args)
            if not ok:
                return False, "camera_capabilities failed"
            for cap in body.get("capabilities", []):
                if cap.get("name") == name:
                    return bool(cap.get("available_now")), cap.get("reason")
            cursor = body.get("next_cursor")
            if not cursor:
                return False, "not advertised"

    def close(self) -> None:
        if self.proc.stdin:
            self.proc.stdin.close()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()


class Gate:
    def __init__(self, gid: str):
        self.gid = gid
        self.steps: list[dict] = []
        self.notes: list[str] = []
        self.manual: list[str] = []
        self.blocked: list[str] = []
        self.pending: str | None = None
        self.metrics: dict = {}

    def check(self, name: str, cond: bool, detail: object = None) -> bool:
        self.steps.append({"step": name, "ok": bool(cond), "detail": detail})
        return bool(cond)

    def block(self, reason: str) -> None:
        self.blocked.append(reason)

    def result(self, backend: str) -> dict:
        failed = not self.steps or any(not s["ok"] for s in self.steps)
        if failed:
            verdict = "fail"
        elif self.blocked:
            verdict = "blocked"
        elif self.pending:
            verdict = "pending-reboot"
        else:
            verdict = "pass"
        if backend == "fake":
            verdict = "fake-" + verdict
        out = {"result": verdict, "steps": self.steps, "notes": self.notes, "manual": self.manual,
               "blocked": self.blocked}
        if self.pending:
            out["pending"] = self.pending
        if self.metrics:
            out["metrics"] = self.metrics
        return out


def register_artifact(data: bytes, env: dict) -> str:
    with tempfile.NamedTemporaryFile(delete=False) as tmp:
        tmp.write(data)
        src = tmp.name
    try:
        return subprocess.check_output([sys.executable, str(ROOT / "camera-mcp"), "--register-artifact", src],
                                       env=env, text=True).strip()
    finally:
        os.unlink(src)


def code(err: dict | None) -> str | None:
    return (err or {}).get("code")


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def file_digest(s: Session, volume: str, path: str, timeout_s: float = 120.0) -> tuple[str | None, object]:
    ok, body, err = s.tool("fs_hash", {"volume": volume, "path": path, "algorithm": "sha256"})
    if not ok:
        return None, err
    deadline = time.monotonic() + timeout_s
    while body.get("state") not in ("succeeded", "failed", "cancelled") and time.monotonic() < deadline:
        time.sleep(0.25)
        ok, job, err = s.tool("job_get", {"job_id": body.get("job_id", "")})
        if not ok:
            return None, err
        body = dict(body, **(job.get("result") or {}), state=job.get("state"))
    return body.get("digest") or body.get("sha256"), body


def etag(s: Session, volume: str, path: str) -> str:
    ok, st, _ = s.tool("fs_stat", {"volume": volume, "path": path})
    return (st or {}).get("etag", "") if ok else ""


def upload(s: Session, env: dict, volume: str, path: str, mode: str, payload: bytes,
           expected_etag: str | None = None, ranges: list | None = None, declared: int | None = None):
    args: dict = {"volume": volume, "path": path, "mode": mode, "size": str(len(payload) if declared is None else declared)}
    if declared is None:
        args["sha256"] = sha(payload)
    if expected_etag is not None:
        args["expected_etag"] = expected_etag
    if ranges is not None:
        args["ranges"] = [{"offset": str(o), "length": str(n)} for o, n in ranges]
    ok, body, err = s.tool("fs_write_begin", args)
    if not ok:
        return False, err, None
    upload_id = body["upload_id"]
    ok, _, err = s.tool("artifact_upload", {"artifact_id": register_artifact(payload, env), "upload_id": upload_id})
    if not ok:
        s.tool("fs_write_abort", {"upload_id": upload_id})
        return False, err, None
    ok, _, err = s.tool("fs_write_commit", {"upload_id": upload_id, "sha256": sha(payload)})
    return ok, err, upload_id


def gate_h03(s: Session, env: dict, volume: str, run: str) -> Gate:
    g = Gate("H03")
    ok, vols, err = s.tool("fs_volumes", {})
    present = [v.get("id") or v.get("volume") for v in (vols or {}).get("volumes", []) if v.get("present", True)]
    g.check(f"volume {volume} present", volume in present, vols or err)
    others = [v for v in present if v and v != volume]
    if others:
        g.manual.append(f"repeat H03 with --volume {','.join(others)} (design: both present media types)")
    base = f"/MCPGATE/{run}"
    payload = bytes((i * 31 + 7) & 0xFF for i in range(70000))
    ok, _, err = s.tool("fs_mkdir", {"volume": volume, "path": base, "parents": True})
    if not g.check("mkdir scratch", ok, err):
        return g
    path = f"{base}/A.BIN"
    try:
        _h03_steps(g, s, env, volume, base, path, payload)
    finally:
        # A failed or aborted run must not leave scratch files on the card.
        left = scrub(s, volume, [f"{base}/SUB/C.BIN", f"{base}/C.BIN", f"{base}/B.BIN", f"{base}/D.BIN", path,
                                 f"{base}/SUB", base])
        if left:
            g.notes.append(f"cleanup removed leftovers: {left}")
        scrub(s, volume, ["/MCPGATE"])  # only goes when no other run left files in it
    ok, _, err = s.tool("fs_stat", {"volume": volume, "path": base})
    g.check("scratch dir gone", not ok and code(err) == "NOT_FOUND", err)
    return g


def scrub(s: Session, volume: str, paths: list) -> list:
    """Best-effort delete of paths that still exist, deepest first. Returns what it removed."""
    removed = []
    for p in paths:
        try:
            ok, st, _ = s.tool("fs_stat", {"volume": volume, "path": p})
            if not ok:
                continue
            ok, _, _ = s.tool("fs_delete", {"volume": volume, "path": p, "expected_etag": (st or {}).get("etag", "")})
            if ok:
                removed.append(p)
        except Exception:  # noqa: BLE001 - cleanup must not mask the gate's own error
            pass
    return removed


def _h03_steps(g: Gate, s: Session, env: dict, volume: str, base: str, path: str, payload: bytes) -> None:
    ok, err, _ = upload(s, env, volume, path, "create", payload)
    g.check("create 70000 bytes", ok, err)
    ok, st, err = s.tool("fs_stat", {"volume": volume, "path": path})
    g.check("stat size", ok and str((st or {}).get("size")) == str(len(payload)), st or err)
    got, detail = file_digest(s, volume, path)
    g.check("camera sha256 matches", got == sha(payload), detail)
    ok, rd, err = s.tool("fs_read", {"volume": volume, "path": path, "length": 64})
    if ok and isinstance(rd, dict) and rd.get("object_id"):
        ok2, dl, err2 = s.tool("artifact_download", {"object_id": rd["object_id"]})
        g.check("download sha256 matches", ok2 and (dl or {}).get("sha256") == sha(payload), dl or err2)
    else:
        g.check("fs_read handle", False, err)

    tail = bytes((i * 7 + 3) & 0xFF for i in range(1000))
    ok, err, _ = upload(s, env, volume, path, "append", tail, expected_etag=etag(s, volume, path))
    g.check("append 1000 bytes", ok, err)
    expect = payload + tail
    got, detail = file_digest(s, volume, path)
    g.check("append sha256 matches", got == sha(expect), detail)

    patch = [(10, b"PATCH"), (60000, b"0123456")]
    ok, err, _ = upload(s, env, volume, path, "patch", b"".join(p for _, p in patch),
                        expected_etag=etag(s, volume, path), ranges=[(o, len(p)) for o, p in patch])
    g.check("patch two ranges", ok, err)
    buf = bytearray(expect)
    for off, data in patch:
        buf[off:off + len(data)] = data
    expect = bytes(buf)
    got, detail = file_digest(s, volume, path)
    g.check("patch sha256 matches", got == sha(expect), detail)

    ok, _, err = s.tool("fs_truncate", {"volume": volume, "path": path, "size": "50000",
                                        "expected_etag": etag(s, volume, path)})
    g.check("truncate to 50000", ok, err)
    expect = expect[:50000]
    got, detail = file_digest(s, volume, path)
    g.check("truncate sha256 matches", got == sha(expect), detail)

    ok, _, err = s.tool("fs_truncate", {"volume": volume, "path": path, "size": "10", "expected_etag": "stale"})
    g.check("stale etag refused", not ok and code(err) in ("CONFLICT", "PRECONDITION_FAILED", "INVALID_ARGUMENT"), err)

    ok, body, err = s.tool("fs_write_begin", {"volume": volume, "path": path, "mode": "replace", "size": "100",
                                              "expected_etag": etag(s, volume, path)})
    if g.check("interrupted replace begins", ok and isinstance(body, dict) and body.get("upload_id"), err):
        up = body["upload_id"]
        s.tool("artifact_upload", {"artifact_id": register_artifact(b"Z" * 50, env), "upload_id": up})
        ok, _, err = s.tool("fs_write_commit", {"upload_id": up})
        g.check("incomplete replace not committed", not ok, err)
        s.tool("fs_write_abort", {"upload_id": up})
        got, detail = file_digest(s, volume, path)
        g.check("original preserved after interruption", got == sha(expect), detail)

    copy = f"{base}/B.BIN"
    ok, _, err = s.tool("fs_copy", {"src_volume": volume, "src_path": path, "dst_volume": volume, "dst_path": copy})
    g.check("copy", ok, err)
    got, detail = file_digest(s, volume, copy)
    g.check("copy sha256 matches", got == sha(expect), detail)
    ok, _, err = s.tool("fs_rename", {"volume": volume, "path": copy, "new_path": f"{base}/C.BIN",
                                      "expected_etag": etag(s, volume, copy)})
    g.check("rename", ok, err)
    s.tool("fs_mkdir", {"volume": volume, "path": f"{base}/SUB"})
    moved = f"{base}/SUB/C.BIN"
    ok, _, err = s.tool("fs_move", {"src_volume": volume, "src_path": f"{base}/C.BIN", "dst_volume": volume,
                                    "dst_path": moved, "expected_etag": etag(s, volume, f"{base}/C.BIN")})
    g.check("move into subdirectory", ok, err)
    ok, _, err = s.tool("fs_stat", {"volume": volume, "path": f"{base}/C.BIN"})
    g.check("move source gone", not ok and code(err) == "NOT_FOUND", err)
    got, detail = file_digest(s, volume, moved)
    g.check("moved sha256 matches", got == sha(expect), detail)

    ok, body, err = s.tool("fs_write_begin", {"volume": volume, "path": f"{base}/D.BIN", "mode": "create", "size": "16"})
    if g.check("aborted create begins", ok and isinstance(body, dict) and body.get("upload_id"), err):
        ok, _, err = s.tool("fs_write_abort", {"upload_id": body["upload_id"]})
        g.check("abort", ok, err)
        ok, _, err = s.tool("fs_stat", {"volume": volume, "path": f"{base}/D.BIN"})
        g.check("aborted file absent", not ok and code(err) == "NOT_FOUND", err)

    for p in (path, moved, f"{base}/SUB", base):
        ok, _, err = s.tool("fs_delete", {"volume": volume, "path": p, "expected_etag": etag(s, volume, p)})
        g.check(f"delete {p.rsplit('/', 1)[-1]}", ok, err)


def alternates(key: str, cur: str) -> list:
    try:
        v = int(cur)
    except (TypeError, ValueError):
        v = None
    if key == "picture_style" and cur:
        return ["Neutral" if cur == "Standard" else "Standard"]
    if key == "wb_mode":
        return ["sunny" if cur != "sunny" else "cloudy"]
    if key == "movie_format":
        parts = (cur or "").split("-", 2)
        if len(parts) != 3 or parts[0] not in ("4k", "fhd"):
            return []
        if parts[0] == "4k":
            return [f"fhd-{parts[1]}-all-i"]
        return [f"fhd-{parts[1]}-{'ipb' if parts[2] == 'all-i' else 'all-i'}"]
    if v is None:
        return []
    if key == "iso":
        return [80] if v == 0 else [v - 8, v + 8]
    if key in ("aperture", "shutter"):
        return [v + 8, v - 8]
    if key == "exposure_compensation":
        return [8, -8] if v == 0 else [0]
    if key == "wb_kelvin":
        return [v - 100, v + 100]
    if key == "drive":
        return [x for x in (4, 5, 0x11, 0) if x != v]
    if key in ("af_mode", "exposure_simulation"):
        return [1 if v != 1 else 0]
    if key == "metering":
        return [3 if v != 3 else 4]
    if key.startswith("picture_style_"):
        return [1 if v != 1 else 0]
    if key in ("wb_shift_gm", "wb_shift_ba"):
        return [1 if v != 1 else 0]
    return []


def canon_get(s: Session, key: str) -> str | None:
    ok, body, _ = s.tool("canon_settings_get", {"keys": [key]})
    vals = (body or {}).get("values") or []
    return vals[0].get("value") if ok and vals else None


def gate_h04(s: Session) -> Gate:
    g = Gate("H04")
    settings, cursor = [], None
    while True:
        args: dict = {"limit": 32}
        if cursor:
            args["cursor"] = cursor
        ok, body, err = s.tool("canon_settings_list", args)
        if not g.check("canon_settings_list page", ok, err if not ok else None):
            return g
        settings += body.get("settings", [])
        cursor = body.get("next_cursor")
        if not cursor:
            break
    writable = [x["key"] for x in settings if x.get("writable")]
    readonly = [x["key"] for x in settings if not x.get("writable")]
    if "movie_format" in writable and not movie_ready(s)[0]:
        writable.remove("movie_format")
        g.metrics["skipped"] = ["movie_format: needs movie LV or stills with LV off"]
    if "high_frame_rate" in writable:
        # It replaces the movie format, so it has its own hardware test.
        writable.remove("high_frame_rate")
        g.metrics.setdefault("skipped", []).append("high_frame_rate: changes the movie format")
    if "image_quality" in writable:
        # It lays out the photo buffer again, so it has its own hardware test.
        writable.remove("image_quality")
        g.metrics.setdefault("skipped", []).append("image_quality: changes the photo buffer")
    if "file_destination" in writable:
        # Later photos and movies would go to the other card.
        writable.remove("file_destination")
        g.metrics.setdefault("skipped", []).append("file_destination: changes the recording card")
    if "movie_servo_af" in writable:
        writable.remove("movie_servo_af")
        g.metrics.setdefault("skipped", []).append("movie_servo_af: needs movie mode")
    _, mode, _ = s.tool("camera_mode_get", {})
    skip = {"clock": "time cannot be restored exactly", "movie_audio": "on hides the gain mode"}
    if (mode or {}).get("mode") != "photo":
        skip.update(af_mode="photo only", exposure_simulation="photo only")
    if canon_get(s, "picture_style") == "Monochrome":
        skip.update(picture_style_saturation="monochrome", picture_style_color_tone="monochrome")
    for key, reason in skip.items():
        if key in writable:
            writable.remove(key)
            g.metrics.setdefault("skipped", []).append(f"{key}: {reason}")
    # Edit the initial style, switch last, then restore the initial style before its sliders.
    if "picture_style" in writable:
        writable.remove("picture_style")
        writable.append("picture_style")
    original = {k: canon_get(s, k) for k in writable + readonly}
    g.metrics["writable"] = writable
    # Exposure compensation needs Auto ISO in M mode, so test it before ISO moves off Auto.
    order = ([k for k in writable if k == "exposure_compensation"] +
             [k for k in writable if k not in ("wb_mode", "exposure_compensation")] +
             [k for k in writable if k == "wb_mode"])
    try:
        for key in order:
            cur = original[key]
            changed = None
            if key == "movie_format" and not alternates(key, cur):
                why = "unreadable" if cur is None else f"no tested alternate for {cur}"
                g.metrics.setdefault("skipped", []).append(f"movie_format: {why}")
                continue
            for alt in alternates(key, cur):
                if str(alt) == str(cur):
                    continue
                ok, body, err = s.tool("canon_settings_set", {"key": key, "value": str(alt)})
                if ok and (body or {}).get("confirmation") == "confirmed":
                    changed = (str(alt), body)
                    break
            if not g.check(f"{key} changed {cur}->{changed[0] if changed else '?'}", changed is not None,
                           changed[1] if changed else err):
                continue
            g.check(f"{key} reads back", canon_get(s, key) == changed[0], canon_get(s, key))
        for key, bad in (("iso", "999999"), ("wb_shift_gm", "12"), ("wb_mode", "bogus"),
                         ("movie_format", "hd-119.88-all-i")):
            if key not in writable:
                continue
            before = canon_get(s, key)
            ok, _, err = s.tool("canon_settings_set", {"key": key, "value": bad})
            g.check(f"{key}={bad} rejected", not ok and (err or {}).get("outcome") == "not_applied", err)
            g.check(f"{key} unchanged after rejection", canon_get(s, key) == before, canon_get(s, key))
        for key in readonly:
            ok, _, err = s.tool("canon_settings_set", {"key": key, "value": str(original[key])})
            g.check(f"read-only {key} not settable", not ok, err)
        ok, body, _ = s.tool("canon_settings_get", {"keys": ["iso"]})
        rev = (body or {}).get("revision", 0)
        alt = alternates("iso", canon_get(s, "iso") or "0")
        ok, _, err = s.tool("canon_settings_set", {"key": "iso", "value": str(alt[0]), "expected_revision": rev - 1})
        g.check("stale expected_revision refused", not ok and code(err) == "CONFLICT", err)
        if "iso" in writable and "wb_shift_ba" in writable:
            iso0 = canon_get(s, "iso")
            ok, body, err = s.tool("canon_settings_set_many", {"policy": "rollback_on_failure", "changes": [
                {"key": "iso", "value": str(alternates("iso", iso0)[0])}, {"key": "wb_shift_ba", "value": "12"}]})
            g.check("failing batch reported", not ok and code(err) in ("PARTIAL", "UNSUPPORTED"), err)
            g.check("failing batch rolled back", canon_get(s, "iso") == iso0, canon_get(s, "iso"))
    finally:
        # Undo in reverse (ISO back to Auto before exposure compensation); wb_mode last
        # because restoring wb_kelvin selects Kelvin mode.
        for key in [k for k in reversed(order) if k != "wb_mode"] + [k for k in order if k == "wb_mode"]:
            # A change still in flight refuses the restore; retry until it settles.
            for _ in range(5):
                if original.get(key) is None or canon_get(s, key) == original[key]:
                    break
                ok, _, err = s.tool("canon_settings_set", {"key": key, "value": str(original[key])})
                if ok or code(err) not in ("BUSY", "OUTCOME_UNKNOWN"):
                    break
                time.sleep(1)
    restored = {k: canon_get(s, k) for k in order}
    g.check("all writable settings restored", all(restored[k] == original[k] for k in order),
            {k: (original[k], restored[k]) for k in order if restored[k] != original[k]})
    g.manual.append("change ISO on the camera body during a batch and confirm the batch reports CONFLICT or the new value")
    return g


def gate_h05(s: Session) -> Gate:
    g = Gate("H05")
    ok, mode0, err = s.tool("camera_mode_get", {})
    if not g.check("camera_mode_get", ok, err):
        return g
    ok, lv0, _ = s.tool("liveview_status", {})
    lv_was_on = (lv0 or {}).get("state") == "on"
    try:
        ok, body, err = s.tool("liveview_enable", {})
        g.check("liveview_enable confirmed", ok and (body or {}).get("actual") == "on", body or err)
        ok, st, err = s.tool("liveview_status", {})
        g.check("status reports LV on", ok and (st or {}).get("state") == "on", st or err)
        if not (mode0 or {}).get("mode") == "video":
            ok, body, err = s.tool("liveview_disable", {})
            g.check("liveview_disable confirmed", ok and (body or {}).get("actual") == "off", body or err)
            ok, st, err = s.tool("liveview_status", {})
            g.check("status reports LV off", ok and (st or {}).get("state") == "off", st or err)
        other = "video" if mode0.get("mode") == "photo" else "photo"
        ok, body, err = s.tool("camera_mode_set", {"mode": other})
        ok2, now, _ = s.tool("camera_mode_get", {})
        if ok:
            g.check(f"mode set to {other} is real", (now or {}).get("mode") == other, now)
            s.tool("camera_mode_set", {"mode": mode0["mode"]})
        else:
            g.check(f"mode set to {other} refused without change", (now or {}).get("mode") == mode0["mode"]
                    and code(err) in ("UNSUPPORTED", "CONFLICT", "NOT_AVAILABLE_IN_STATE", "PHYSICAL_ACTION_REQUIRED"), err)
            if code(err) in ("CONFLICT", "NOT_AVAILABLE_IN_STATE", "PHYSICAL_ACTION_REQUIRED"):
                g.notes.append(f"photo/video switch conflict reported: {err.get('message')}")
            else:
                g.block(f"camera_mode_set {other}: {(err or {}).get('message')}")
        exp0 = mode0.get("exposure")
        target = "Av" if exp0 != "Av" else "M"
        ok, body, err = s.tool("camera_exposure_mode_set", {"mode": target})
        ok2, now, _ = s.tool("camera_mode_get", {})
        if ok:
            g.check(f"exposure mode {target} is real", (now or {}).get("exposure") == target, now)
            if exp0 in ("P", "Tv", "Av", "M", "B"):
                s.tool("camera_exposure_mode_set", {"mode": exp0})
        else:
            g.check("exposure mode refusal leaves dial value", (now or {}).get("exposure") == exp0, err)
            g.notes.append(f"camera_exposure_mode_set refused: {(err or {}).get('message')}")
    finally:
        s.tool("liveview_enable" if lv_was_on else "liveview_disable", {})
    ok, final, _ = s.tool("camera_mode_get", {})
    g.check("mode restored", ok and final.get("mode") == mode0.get("mode") and final.get("exposure") == mode0.get("exposure"),
            {"before": mode0, "after": final})
    g.manual.append("flip the physical photo/video LV switch during camera_mode_set and confirm a conflict, not success")
    return g


def capture_files(body: dict) -> list:
    files = body.get("files") or ([body["file"]] if body.get("file") else [])
    return [f for f in files if f]


def gate_h06(s: Session, volume: str) -> Gate:
    g = Gate("H06")
    ok, body, err = s.tool("photo_capture", {"destination": "card", "autofocus": False, "timeout_ms": 15000})
    if not g.check("photo_capture", ok and (body or {}).get("state") == "succeeded", body or err):
        return g
    g.check("finalized", body.get("finalized") is True, body)
    if body.get("shutter_before") is None and body.get("shutter_after") is None:
        g.notes.append(f"shutter count not used: {body.get('reason')}")
        free_drop = int(body.get("free_before") or 0) - int(body.get("free_after") or 0)
        g.check("card space or remaining shots fell",
                free_drop >= int(body.get("bytes") or 1)
                or (body.get("remaining_after") or 0) < (body.get("remaining_before") or 0), body)
    else:
        g.check("shutter count advanced by one", body.get("shutter_after") == (body.get("shutter_before") or 0) + 1, body)
    files = capture_files(body)
    g.check("file reported", bool(files), body)
    for f in files:
        ok, st, err = s.tool("fs_stat", {"volume": volume, "path": f})
        g.check(f"{f} exists with size", ok and int((st or {}).get("size") or 0) > 0, st or err)
        got, detail = file_digest(s, volume, f)
        g.check(f"{f} hashes", bool(got), detail)
    for tool, args, expect in (("photo_burst", {"count": 2, "interval_ms": 500, "autofocus": False}, 2),
                               ("photo_bracket", {"ev_offsets": [-8, 0, 8], "restore": True}, 3)):
        avail, reason = s.available(tool)
        if not avail:
            g.notes.append(f"{tool} not advertised: {reason}")
            continue
        ok, body, err = s.tool(tool, args)
        g.check(f"{tool} succeeded", ok, body if ok else err)
        files = capture_files(body or {})
        g.check(f"{tool} produced {expect} files", len(files) == expect, body)
    g.manual.append("unplug USB during photo_capture, reconnect, retry the same request: exactly one new file")
    return g


def gate_h07(s: Session, volume: str, seconds: float) -> Gate:
    g = Gate("H07")
    ok, body, err = s.tool("video_start", {"backend": "canon"})
    if not ok and code(err) == "UNSUPPORTED":
        g.block(f"video_start canon: {(err or {}).get('message')}")
        return g
    if not g.check("video_start canon", ok and (body or {}).get("recording_id"), body or err):
        return g
    rec = body["recording_id"]
    time.sleep(seconds)
    ok, st, err = s.tool("video_status", {"recording_id": rec})
    g.check("recording while running", ok and (st or {}).get("state") == "recording", st or err)
    ok, body, err = s.tool("video_stop", {"recording_id": rec})
    g.check("video_stop finalized", ok and (body or {}).get("finalized") is True, body or err)
    clip = (body or {}).get("file")
    if g.check("clip reported", bool(clip), body):
        ok, st, err = s.tool("fs_stat", {"volume": volume, "path": clip})
        g.check("clip exists with size", ok and int((st or {}).get("size") or 0) > 0, st or err)
    ok, again, err = s.tool("video_stop", {"recording_id": rec})
    g.check("second stop reports no new clip", not ok or (again or {}).get("file") == clip, again or err)
    ok, fmts, _ = s.tool("video_formats", {"backend": "ml_raw"})
    g.notes.append(f"ml_raw formats advertised: {len((fmts or {}).get('formats') or [])}; ML RAW recording is not run by this gate")
    return g


def gate_h08(s: Session, frames: int) -> Gate:
    g = Gate("H08")
    ok, lv0, _ = s.tool("liveview_status", {})
    lv_was_on = (lv0 or {}).get("state") == "on"
    try:
        ok, body, err = s.tool("liveview_enable", {})
        if not g.check("liveview_enable", ok, err):
            return g
        ok, _, err = s.tool("liveview_frame", {"format": "jpeg"})
        if not ok and code(err) == "UNSUPPORTED":
            g.block(f"LV JPEG: {(err or {}).get('message')}")
        elif ok:
            g.notes.append("LV JPEG snapshot available")
        deadline = time.monotonic() + 3
        while True:
            t0 = time.monotonic()
            ok, fr, err = s.tool("liveview_frame", {"format": "yuv"})
            lat = round((time.monotonic() - t0) * 1000, 1)
            if ok or code(err) != "NOT_AVAILABLE_IN_STATE" or not (err or {}).get("retryable") \
                    or time.monotonic() > deadline:
                break
            time.sleep(0.2)
        if not ok and code(err) == "NOT_AVAILABLE_IN_STATE" and "only mapped" in (err or {}).get("message", ""):
            g.block(f"YUV snapshot: {err['message']}; set movie mode at 25 fps on the body")
            return g
        if not g.check("yuv snapshot", ok and (fr or {}).get("object_id"), fr or err):
            return g
        g.check("snapshot is yuv422 with pitch", fr.get("format") == "yuv" and fr.get("packing") == "yuv422"
                and int(fr.get("pitch") or 0) >= 2 * int(fr.get("width") or 0) > 0, fr)
        ok, dl, err = s.tool("artifact_download", {"object_id": fr["object_id"]})
        g.check("snapshot bytes match pitch*height", ok and int((dl or {}).get("size") or -1)
                == int(fr.get("pitch") or 0) * int(fr.get("height") or 0), dl or err)
        old = fr["object_id"]
        ok, fr2, _ = s.tool("liveview_frame", {"format": "yuv"})
        ok, _, err = s.tool("artifact_download", {"object_id": old})
        g.check("superseded snapshot handle is stale", not ok, err)
        ok, st, err = s.tool("liveview_stream_open", {"format": "yuv", "max_fps": 5})
        if g.check("stream open", ok and (st or {}).get("stream_id"), st or err):
            sid, seq, lats, seqs = st["stream_id"], None, [], []
            for _ in range(frames):
                t0 = time.monotonic()
                args = {"stream_id": sid, "timeout_ms": 2000}
                if seq is not None:
                    args["after_seq"] = seq
                ok, nx, err = s.tool("liveview_stream_next", args)
                if not ok:
                    g.check("stream_next", False, err)
                    break
                lats.append((time.monotonic() - t0) * 1000)
                seq = nx.get("sequence")
                seqs.append(seq)
                if nx.get("frame"):
                    s.tool("fs_transfer_close", {"object_id": nx["frame"]})
            g.check("stream sequence strictly increases", all(b > a for a, b in zip(seqs, seqs[1:])) and len(seqs) == frames,
                    seqs)
            if lats:
                g.metrics["stream_latency_ms"] = {"p50": round(statistics.median(lats), 1), "max": round(max(lats), 1),
                                                  "n": len(lats)}
            s.tool("liveview_stream_close", {"stream_id": sid})
            ok, _, err = s.tool("liveview_stream_next", {"stream_id": sid, "timeout_ms": 100})
            g.check("closed stream is stale", not ok and code(err) in ("STALE_HANDLE", "NOT_FOUND"), err)
        g.metrics["snapshot_latency_ms"] = lat
    finally:
        if not lv_was_on:
            s.tool("liveview_disable", {})
    return g


def gate_h09(s: Session, env: dict) -> Gate:
    g = Gate("H09")
    ok, body, err = s.tool("ram_alloc", {"size": 4096, "zero": True, "label": "gate"})
    if not g.check("alloc 4096 zeroed", ok and isinstance(body, dict) and body.get("object_id"), err):
        return g
    oid = body["object_id"]
    ok, rd, err = s.tool("ram_read", {"object_id": oid, "offset": 0, "length": 64})
    g.check("reads zero", ok and set(bytes.fromhex((rd or {}).get("hex", "ff"))) == {0}, rd or err)
    pattern = bytes((i * 13 + 1) & 0xFF for i in range(256))

    def read_back(obj: str, off: int, n: int) -> bytes:
        got = b""
        for o in range(off, off + n, 64):
            ok, rd, _ = s.tool("ram_read", {"object_id": obj, "offset": o, "length": min(64, off + n - o)})
            got += bytes.fromhex((rd or {}).get("hex", "")) if ok else b""
        return got

    ok, body, err = s.tool("ram_write_begin", {"object_id": oid, "offset": 128, "length": len(pattern)})
    if g.check("write_begin", ok and isinstance(body, dict) and body.get("upload_id"), err):
        ok, _, err = s.tool("artifact_upload", {"artifact_id": register_artifact(pattern, env), "upload_id": body["upload_id"]})
        g.check("upload 256 bytes", ok, err)
        ok, cm, err = s.tool("ram_write_commit", {"upload_id": body["upload_id"], "sha256": sha(pattern)})
        g.check("write_commit readback digest", ok and (cm or {}).get("readback") == sha(pattern), cm or err)
        stale = oid
        oid = (cm or {}).get("object_id") or oid
        ok, _, err = s.tool("ram_read", {"object_id": stale, "offset": 0, "length": 16})
        g.check("pre-write generation stale", not ok and code(err) == "STALE_HANDLE", err)
        g.check("readback byte-for-byte", read_back(oid, 128, len(pattern)) == pattern, None)
    ok, rs, err = s.tool("ram_resize", {"object_id": oid, "new_size": 8192, "zero_extend": True})
    g.check("resize to 8192", ok, rs or err)
    oid = (rs or {}).get("object_id") or oid
    g.check("resize preserves data", read_back(oid, 128, len(pattern)) == pattern, None)
    ok, rd, err = s.tool("ram_read", {"object_id": oid, "offset": 4096, "length": 64})
    g.check("resize zero-extends", ok and set(bytes.fromhex((rd or {}).get("hex", "ff"))) == {0}, rd or err)
    ok, _, err = s.tool("ram_zero", {"object_id": oid, "offset": 128, "length": 256})
    g.check("zero range", ok, err)
    if ok:
        ok2, zr, _ = s.tool("ram_list", {})
        for obj in (zr or {}).get("objects", []):
            if obj.get("object_id", "").rsplit("-", 1)[0] == oid.rsplit("-", 1)[0]:
                oid = obj["object_id"]
    ok, rd, err = s.tool("ram_read", {"object_id": oid, "offset": 128, "length": 64})
    g.check("zeroed readback", ok and set(bytes.fromhex((rd or {}).get("hex", "ff"))) == {0}, rd or err)
    ok, _, err = s.tool("ram_read", {"object_id": oid, "offset": 8190, "length": 64})
    g.check("out-of-bounds read rejected", not ok, err)
    ok, _, err = s.tool("ram_region_read", {"region_id": "rom0", "offset": 0, "length": 16})
    g.check("non-allowlisted region rejected", not ok, err)
    ok, _, err = s.tool("ram_free", {"object_id": oid})
    g.check("free", ok, err)
    ok, _, err = s.tool("ram_read", {"object_id": oid, "offset": 0, "length": 16})
    g.check("freed object stale", not ok, err)
    return g


def gate_h10(s: Session) -> Gate:
    g = Gate("H10")
    ok, lst, err = s.tool("sensors_list", {"limit": 32})
    sensors = (lst or {}).get("sensors") or (lst or {}).get("items") or []
    if not g.check("sensors_list", ok and sensors, lst or err):
        return g
    ids = [x.get("id") for x in sensors if x.get("id")][:16]
    t0 = time.monotonic()
    ok, rd, err = s.tool("sensors_read", {"ids": ids})
    g.check("sensors_read round trip ms", ok, {"ms": round((time.monotonic() - t0) * 1000, 1)})
    samples = (rd or {}).get("samples") or (rd or {}).get("values") or []
    g.check("one sample per id", len(samples) == len(ids), {"ids": len(ids), "samples": len(samples)})
    for smp in samples:
        sid = smp.get("id")
        if smp.get("value") is None:
            g.check(f"{sid} null with reason", bool(smp.get("reason")), smp)
        else:
            g.check(f"{sid} has unit and provenance", bool(smp.get("unit")) and bool(smp.get("source") or smp.get("quality")), smp)
    return g


H11_KEY = "card.test"


def gate_h11(s: Session, backend: str, state_file: Path | None, verify: bool) -> Gate:
    g = Gate("H11")
    if verify:
        st = json.loads(state_file.read_text())
        ok, body, err = s.tool("ml_settings_get", {"keys": [st["key"]]})
        val = ((body or {}).get("values") or [{}])[0].get("value")
        g.check(f"{st['key']} persisted across reboot", ok and val == st["new"], body or err)
        ok, body, err = s.tool("ml_settings_set", {"key": st["key"], "value": st["original"], "persist": True})
        g.check("original restored and saved", ok and (body or {}).get("value") == st["original"], body or err)
        return g
    ok, body, err = s.tool("ml_settings_get", {"keys": [H11_KEY]})
    original = ((body or {}).get("values") or [{}])[0].get("value")
    if not g.check(f"{H11_KEY} readable", ok and original is not None, body or err):
        return g
    new = 0 if original else 1
    ok, body, err = s.tool("ml_settings_set", {"key": H11_KEY, "value": new, "persist": True})
    g.check(f"{H11_KEY} set {original}->{new} persist", ok and (body or {}).get("value") == new, body or err)
    g.check("restart_required accurate", (body or {}).get("restart_required") is False, body)
    ok, auto_body, err = s.tool("ml_settings_get", {"keys": ["module.autoload"]})
    auto_orig = ((auto_body or {}).get("values") or [{}])[0].get("value")
    if not g.check("module.autoload readable", ok and auto_orig is not None, auto_body or err):
        return g
    auto_probe = 0 if auto_orig else 1
    ok, body, err = s.tool("ml_settings_set", {"key": "module.autoload", "value": auto_probe})
    g.check("module.autoload flags restart_required", ok and (body or {}).get("restart_required") is True, body or err)
    ok, body, err = s.tool("ml_settings_set", {"key": "module.autoload", "value": auto_orig, "persist": True})
    g.check("module.autoload restored", ok and (body or {}).get("value") == auto_orig, body or err)
    ok, body, err = s.tool("ml_settings_save", {})
    g.check("save succeeded without durability claim", ok and (body or {}).get("durable") is False, body or err)
    ok, body, err = s.tool("ml_settings_set", {"key": "mcp.writes", "value": 1})
    g.check("MCP write unlock is not an ML setting", not ok, err)
    if backend == "fake":
        ok, body, err = s.tool("ml_settings_set", {"key": H11_KEY, "value": original, "persist": True})
        g.check("restored on fake", ok, err)
        g.notes.append("reboot readback not exercised on fake")
        return g
    if state_file:
        state_file.write_text(json.dumps({"key": H11_KEY, "original": original, "new": new}) + "\n")
    g.pending = f"restart the camera, then rerun with --gates H11 --h11-verify --h11-state {state_file}"
    return g


def gate_h13(s: Session, backend: str) -> Gate:
    g = Gate("H13")
    ok, p0, err = s.tool("power_status", {})
    if not g.check("power_status with no keep-awake lease", ok and p0.get("keepawake") is False, p0 or err):
        return g
    ok, a0, _ = s.tool("power_autosleep_get", {})
    duration = 1 if backend == "fake" else 3
    ok, lease, err = s.tool("power_keepawake", {"duration_s": duration, "reason": "gate H13"})
    g.check("keep-awake accepted", ok and (lease or {}).get("effective") is True, lease or err)
    ok, p1, _ = s.tool("power_status", {})
    g.check("keep-awake visible", (p1 or {}).get("keepawake") is True, p1)
    expired = False
    deadline = time.monotonic() + duration + 30
    while time.monotonic() < deadline:
        if backend != "fake":
            time.sleep(0.5)
        ok, p2, err = s.tool("power_status", {})
        if ok and p2.get("keepawake") == p0.get("keepawake"):
            expired = True
            break
    g.check("expiry restores prior keep-awake state", expired, p2 if ok else err)
    ok, lease, err = s.tool("power_keepawake", {"duration_s": 60, "reason": "gate H13 release"})
    if ok:
        ok, _, err = s.tool("power_keepawake_release", {"lease_id": lease.get("lease_id", "")})
        g.check("explicit release", ok, err)
        ok, p3, _ = s.tool("power_status", {})
        g.check("release restores prior state", (p3 or {}).get("keepawake") == p0.get("keepawake"), p3)
    ok, a1, _ = s.tool("power_autosleep_get", {})
    g.check("auto power-off unchanged", a1 == a0, {"before": a0, "after": a1})
    for tool in ("power_standby", "power_wake"):
        ok, _, err = s.tool(tool, {})
        g.check(f"{tool} reported unsupported with reason", not ok and code(err) == "UNSUPPORTED"
                and bool((err or {}).get("message")), err)
    g.manual.append("camera_restart active_work=stop_and_finalize during Canon recording: clip finalized after restart")
    return g


def gate_h14(backend: str, path: str | None, env: dict, volume: str) -> Gate:
    g = Gate("H14")
    ro = Session(backend, path, "read-only", env)
    try:
        ok, _, err = ro.tool("fs_mkdir", {"volume": volume, "path": "/MCPDENY"})
        g.check("read-only mkdir denied", not ok and code(err) in ("PERMISSION_DENIED", "JSONRPC"), err)
        ok, _, err = ro.tool("ram_alloc", {"size": 64})
        g.check("read-only ram_alloc denied", not ok, err)
        ok, _, err = ro.tool("canon_settings_set", {"key": "iso", "value": "0"})
        g.check("read-only canon set denied", not ok, err)
        ok, _, err = ro.tool("ml_update_begin", {"kind": "module", "manifest": {}})
        g.check("read-only update denied", not ok, err)
        ok, _, err = ro.tool("fs_read", {"volume": volume, "path": "/ML/SETTINGS/MCP.KEY"})
        g.check("grant key unreadable", not ok, err)
    finally:
        ro.close()
    rw = Session(backend, path, "destructive", env)
    try:
        ok, _, err = rw.tool("fs_mkdir", {"volume": volume, "path": "/ML/SETTINGS/MCPDENY"})
        g.check("protected /ML/SETTINGS mkdir refused", not ok, err)
        ok, _, err = rw.tool("fs_write_begin", {"volume": volume, "path": "/AUTOEXEC.BIN", "mode": "replace", "size": "4",
                                                "expected_etag": etag(rw, volume, "/AUTOEXEC.BIN") or "x"})
        g.check("autoexec.bin replace refused", not ok, err)
        ok, _, err = rw.tool("fs_write_begin", {"volume": volume, "path": "/ML/SETTINGS/../SETTINGS/MCP.KEY",
                                                "mode": "replace", "size": "4", "expected_etag": "x"})
        g.check("dot-dot path to grant key refused", not ok, err)
    finally:
        rw.close()
    with tempfile.NamedTemporaryFile(delete=False) as tmp:
        tmp.write(os.urandom(32))
        wrong = tmp.name
    try:
        if backend == "usb":
            bad = Session(backend, path, "destructive", dict(env, CAMERA_MCP_GRANT_KEY_FILE=wrong))
            try:
                ok, _, err = bad.tool("fs_rename", {"volume": volume, "path": "/MCPNONE", "new_path": "/MCPNONE2",
                                                    "expected_etag": "x"})
                g.check("wrong-key grant rejected", not ok and code(err) not in ("NOT_FOUND",), err)
            finally:
                bad.close()
        else:
            g.notes.append("wrong-key grant not exercised: the fake server signs with the simulator key")
    finally:
        os.unlink(wrong)
    g.notes.append("expired and replayed grants are covered by host tests (test_core grant cases); not replayed on USB")
    return g


def pick_soak_file(s: Session, volume: str) -> str | None:
    for cand in ("/ML/modules/5D4_133.sym", "/DCIM/README.TXT"):
        ok, st, _ = s.tool("fs_stat", {"volume": volume, "path": cand})
        if ok and int((st or {}).get("size") or 0) > 0:
            return cand
    return None


def gate_h15(s: Session, backend: str, volume: str, seconds: float, calls: int, capture_every: int) -> Gate:
    g = Gate("H15")
    soak_file = pick_soak_file(s, volume)
    g.check("soak file found", bool(soak_file), soak_file)
    ok, d0, err = s.tool("diag_status", {})
    if not g.check("diag_status baseline", ok, err):
        return g
    lats: list[float] = []
    errors: dict = {}
    throttled0 = s.throttled
    n = 0
    start = time.monotonic()
    pace = 0.0 if backend == "fake" else 1 / 15
    plan = [("camera_state", {}), ("sensors_read", {"ids": ["battery_percent", "heap_free"]}), ("diag_status", {})]
    while (n < calls) if backend == "fake" else (time.monotonic() - start < seconds):
        n += 1
        if capture_every and n % capture_every == 0:
            name, args = "photo_capture", {"destination": "card", "autofocus": False}
        elif soak_file and n % 5 == 0:
            name, args = "fs_read", {"volume": volume, "path": soak_file, "length": 16}
        else:
            name, args = plan[n % len(plan)]
        t0 = time.monotonic()
        ok, body, err = s.tool(name, args)
        lats.append((time.monotonic() - t0) * 1000)
        if ok and name == "fs_read" and (body or {}).get("object_id"):
            s.tool("fs_transfer_close", {"object_id": body["object_id"]})
        if not ok:
            errors[f"{name}:{code(err)}"] = errors.get(f"{name}:{code(err)}", 0) + 1
        if pace:
            time.sleep(pace)
    throttled = s.throttled - throttled0
    ok, d1, _ = s.tool("diag_status", {})
    ok, ev, _ = s.tool("events_poll", {"limit": 1})
    lats.sort()
    g.metrics = {"calls": n, "seconds": round(time.monotonic() - start, 1), "throttled": throttled, "errors": errors,
                 "p50_ms": round(lats[len(lats) // 2], 1), "p95_ms": round(lats[int(len(lats) * 0.95) - 1], 1),
                 "max_ms": round(lats[-1], 1), "heap_before": d0.get("free_heap"), "heap_after": (d1 or {}).get("free_heap"),
                 "handles_before": d0.get("handles"), "handles_after": (d1 or {}).get("handles")}
    g.check("no unexpected errors", not errors, errors)
    g.check("handles back to baseline", (d1 or {}).get("handles") == d0.get("handles"), g.metrics)
    if isinstance(d0.get("free_heap"), int) and isinstance((d1 or {}).get("free_heap"), int):
        g.check("heap drift under 64 KiB", d0["free_heap"] - d1["free_heap"] < 65536, g.metrics)
    g.check("no stall over 5 s", lats[-1] < 5000, g.metrics)
    g.check("event queue did not overflow", (ev or {}).get("overflow") is False, ev)
    if backend != "fake":
        g.check("not throttled at operator pace", throttled == 0, throttled)
    if not capture_every:
        g.manual.append("rerun with --soak-capture N for the mixed capture soak")
    g.manual.append("after the soak, confirm normal Canon shooting, playback and ML menu on the body")
    return g


def movie_ready(s: Session) -> tuple[bool, object]:
    """movie_format writes need movie mode with Live View, or stills mode with Live View off."""
    ok, body, err = s.tool("camera_state", {})
    if not ok:
        return False, err
    mode, lv = (body or {}).get("mode"), (body or {}).get("liveview")
    return (mode == "video" and lv == "on") or (mode == "photo" and lv == "off"), {"mode": mode, "liveview": lv}


def movie_check(s: Session, target: str) -> Gate:
    """Change only movie_format to target, read it back and restore it."""
    g = Gate("MOVIE")
    ready, detail = movie_ready(s)
    if not g.check("movie LV, or stills with LV off", ready, detail):
        return g
    original = canon_get(s, "movie_format")
    g.metrics["original"] = original
    if not g.check("movie_format readable and listed", original is not None and not original.startswith("raw:"),
                   original):
        return g
    try:
        ok, body, err = s.tool("canon_settings_set", {"key": "movie_format", "value": target})
        g.check(f"set {target} confirmed", ok and (body or {}).get("confirmation") == "confirmed",
                body if ok else err)
        g.check(f"reads back {target}", canon_get(s, "movie_format") == target, canon_get(s, "movie_format"))
    finally:
        for _ in range(5):
            if canon_get(s, "movie_format") == original:
                break
            ok, _, err = s.tool("canon_settings_set", {"key": "movie_format", "value": original})
            if ok or code(err) not in ("BUSY", "OUTCOME_UNKNOWN"):
                break
            time.sleep(1)
    restored = canon_get(s, "movie_format")
    g.metrics["restored"] = restored
    g.check(f"restored {original}", restored == original, restored)
    return g


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--backend", choices=["usb", "fake"], default="usb")
    ap.add_argument("--path", default=None, help="USB bus:address")
    ap.add_argument("--volume", default="sd", choices=["sd", "cf"])
    ap.add_argument("--gates", default="H10,H14", help="comma list or 'all'")
    ap.add_argument("--json", type=Path, default=None)
    ap.add_argument("--video-seconds", type=float, default=3.0)
    ap.add_argument("--lv-frames", type=int, default=10)
    ap.add_argument("--soak-seconds", type=float, default=600.0)
    ap.add_argument("--soak-calls", type=int, default=300, help="fake backend soak length")
    ap.add_argument("--soak-capture", type=int, default=0, help="photo_capture every N soak calls (0 = off)")
    ap.add_argument("--h11-state", type=Path, default=None)
    ap.add_argument("--h11-verify", action="store_true")
    ap.add_argument("--movie-format", default=None, help="only change movie_format to this value and restore it")
    a = ap.parse_args()
    gates = list(GATES) if a.gates == "all" else [x.strip().upper() for x in a.gates.split(",") if x.strip()]
    unknown = [x for x in gates if x not in GATES]
    if unknown:
        ap.error(f"unsupported gates: {unknown}")
    if a.backend == "usb" and not a.path:
        ap.error("--path BUS:ADDR is required for usb")
    if a.h11_verify and not a.h11_state:
        ap.error("--h11-verify needs --h11-state")
    env = os.environ.copy()
    tmpstore = None
    if a.backend == "fake":
        tmpstore = tempfile.mkdtemp(prefix="gate-artifacts-")
        env.update(CAMERA_MCP_APPROVE="1", CAMERA_MCP_TEST="1", CAMERA_MCP_ARTIFACTS=tmpstore)
    if a.backend == "usb" and "H11" in gates and not a.h11_state:
        a.h11_state = Path(tempfile.gettempdir()) / "mcp-h11-state.json"
    if a.backend == "usb" and "H15" in gates and a.soak_capture:
        PROFILE["H15"] = "control"
    if a.movie_format:
        gates = []
    run = time.strftime("G%H%M%S")
    report = {"generated": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "backend": a.backend,
              "path": a.path, "volume": a.volume, "gates": {},
              "note": "fake results are not hardware evidence" if a.backend == "fake" else "hardware run"}
    try:
        for gid in gates:
            try:
                if gid == "H14":
                    g = gate_h14(a.backend, a.path, env, a.volume)
                else:
                    s = Session(a.backend, a.path, PROFILE[gid], env)
                    try:
                        g = {"H03": lambda: gate_h03(s, env, a.volume, run),
                             "H04": lambda: gate_h04(s),
                             "H05": lambda: gate_h05(s),
                             "H06": lambda: gate_h06(s, a.volume),
                             "H07": lambda: gate_h07(s, a.volume, a.video_seconds),
                             "H08": lambda: gate_h08(s, a.lv_frames),
                             "H09": lambda: gate_h09(s, env),
                             "H10": lambda: gate_h10(s),
                             "H11": lambda: gate_h11(s, a.backend, a.h11_state, a.h11_verify),
                             "H13": lambda: gate_h13(s, a.backend),
                             "H15": lambda: gate_h15(s, a.backend, a.volume, a.soak_seconds, a.soak_calls,
                                                     a.soak_capture)}[gid]()
                    finally:
                        s.close()
                report["gates"][gid] = g.result(a.backend)
            except Exception as exc:  # noqa: BLE001 - report every gate
                report["gates"][gid] = {"result": "error", "error": f"{type(exc).__name__}: {exc}"}
        if a.movie_format:
            s = Session(a.backend, a.path, "control", env)
            try:
                report["gates"]["MOVIE"] = movie_check(s, a.movie_format).result(a.backend)
            finally:
                s.close()
    finally:
        if tmpstore:
            subprocess.run(["rm", "-rf", tmpstore], check=False)
    text = json.dumps(report, indent=2)
    if a.json:
        a.json.parent.mkdir(parents=True, exist_ok=True)
        a.json.write_text(text + "\n", encoding="utf-8")
    for gid, r in report["gates"].items():
        bad = [s["step"] for s in r.get("steps", []) if not s["ok"]]
        line = f"{gid} {r['result']}"
        if bad:
            line += f" failed: {bad}"
        if r.get("blocked"):
            line += f" blocked: {r['blocked']}"
        if r.get("error"):
            line += f" {r['error']}"
        print(line)
    good = ("pass", "fake-pass", "blocked", "fake-blocked", "pending-reboot", "fake-pending-reboot")
    return 0 if all(r["result"] in good for r in report["gates"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
