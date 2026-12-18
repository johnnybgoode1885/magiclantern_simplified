#!/usr/bin/env python3
"""Hardware validation gates H01–H15 for MCP USB.

Without a Canon 5D4 on USB every gate is reported blocked (not pass).
Simulator results are never recorded as hardware passes.

Usage:
  python3 tools/camera_mcp/hw_gates.py            # status + auto-run what is safe
  python3 tools/camera_mcp/hw_gates.py --check     # USB presence only
  python3 tools/camera_mcp/hw_gates.py --json PATH # write machine-readable report
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

VIDPID = "04a9:3281"
GATES = {
    "H01": "Baseline Canon/ML with service off; USB enum + stock PTP unchanged",
    "H02": "Native HELLO + read-only tools/list/call; reconnect stress",
    "H03": "Ordinary-file CRUD on present media; hashes; interrupt recovery",
    "H04": "Advertised Canon properties set/readback; unsupported rejected",
    "H05": "Photo/video mode + LV on/off; physical switch conflicts honest",
    "H06": "Photo capture finalize + integrity; no duplicate on lost ack",
    "H07": "Canon video start/stop/clip; ML RAW only if advertised",
    "H08": "LV snapshot/stream latency; no stale handles",
    "H09": "Owned RAM CRUD byte-for-byte; OOB/forbidden rejected",
    "H10": "Sensors units/provenance; unavailable channels null",
    "H11": "ML settings change/save/reboot/readback",
    "H12": "Update staging/verify/commit on sacrificial media",
    "H13": "Keep-awake expiry; restart; unsupported standby/wake honest",
    "H14": "Read-only + grant denial + protected paths (host proven ≠ HW)",
    "H15": "Soak mixed workload; no leaks or camera regression",
}


def _utc() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def find_canon() -> list[str]:
    try:
        out = subprocess.check_output(["lsusb", "-d", VIDPID], text=True, stderr=subprocess.DEVNULL)
    except (subprocess.CalledProcessError, FileNotFoundError):
        return []
    return [ln.strip() for ln in out.splitlines() if ln.strip()]


def run_hello_usb(device: str | None) -> dict:
    """Attempt one HELLO via camera-mcp USB transport. Raises on failure."""
    root = Path(__file__).resolve().parent
    cmd = [sys.executable, str(root / "camera-mcp"), "--backend", "usb", "--profile", "read-only"]
    if device:
        cmd.extend(["--device", device])
    # One-shot JSON-RPC over stdio: initialize then tools/list then exit.
    payload = (
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{'
        '"protocolVersion":"2024-11-05","capabilities":{},'
        '"clientInfo":{"name":"hw_gates","version":"0"}}}\n'
        '{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}}\n'
    )
    proc = subprocess.run(
        cmd,
        input=payload,
        text=True,
        capture_output=True,
        timeout=30,
        check=False,
    )
    return {
        "returncode": proc.returncode,
        "stdout_tail": proc.stdout[-2000:],
        "stderr_tail": proc.stderr[-1000:],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true", help="exit 2 if Canon USB absent")
    ap.add_argument("--device", default=None, help="Canon serial for HELLO")
    ap.add_argument("--json", type=Path, default=None, help="write report JSON")
    ap.add_argument("--try-hello", action="store_true", help="if camera present, run H02 HELLO once")
    ap.add_argument(
        "--require-pass",
        action="store_true",
        help="exit 2 unless every gate result is pass (never true without a body)",
    )
    args = ap.parse_args()

    devices = find_canon()
    present = len(devices) > 0
    report = {
        "generated": _utc(),
        "vid_pid": VIDPID,
        "devices": devices,
        "present": present,
        "gates": {},
        "note": "Simulator/host tests are not hardware evidence.",
    }

    for gid, desc in GATES.items():
        report["gates"][gid] = {
            "description": desc,
            "result": "blocked" if not present else "pending",
            "notes": "no Canon USB device" if not present else "camera present; operator must execute procedure",
        }

    # H14 has host/sim coverage but is still not a hardware pass.
    if not present:
        report["gates"]["H14"]["notes"] = "host/sim grant tests exist; hardware body not attached"
        report["gates"]["H14"]["result"] = "blocked"

    if present and args.try_hello:
        try:
            hello = run_hello_usb(args.device)
            ok = hello["returncode"] == 0 and "MLMP" in hello.get("stdout_tail", "")
            report["gates"]["H02"]["result"] = "pass" if ok else "fail"
            report["gates"]["H02"]["notes"] = hello
            report["gates"]["H01"]["result"] = "pending"
            report["gates"]["H01"]["notes"] = "enumeration ok; stock PTP baseline still operator-confirmed"
        except Exception as exc:  # noqa: BLE001 — report path
            report["gates"]["H02"]["result"] = "fail"
            report["gates"]["H02"]["notes"] = str(exc)

    text_lines = [
        f"MCP hardware gates · {_utc()}",
        f"Canon {VIDPID}: {'PRESENT · ' + '; '.join(devices) if present else 'ABSENT'}",
        "",
    ]
    for gid, g in report["gates"].items():
        text_lines.append(f"{gid}  {g['result']:8}  {g['notes'] if isinstance(g['notes'], str) else g['result']}")
    text_lines.append("")
    text_lines.append(report["note"])
    text = "\n".join(text_lines) + "\n"
    sys.stdout.write(text)

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.require_pass:
        if any(g["result"] != "pass" for g in report["gates"].values()):
            return 2
        return 0
    if args.check:
        return 0 if present else 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
