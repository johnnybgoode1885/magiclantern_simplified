"""Operator approval outside model control."""
from __future__ import annotations

import json
import os
import select
import termios

PROFILES = {
    "read-only": 0,
    "control": 1,
    "destructive": 2,
    "maintenance": 3,
    "debug-ram": 4,
}


def effective_risk(tool: str, arguments: dict, risk_profile: int) -> int:
    risk = risk_profile
    if arguments.get("overwrite") is True or arguments.get("mode") in ("replace", "patch"):
        risk = max(risk, 2)
    if tool == "fs_create" and arguments.get("exclusive") is False:
        risk = max(risk, 2)
    if tool == "artifact_download":
        risk = max(risk, 0)
    if arguments.get("persist") is True or tool == "ml_settings_save":
        risk = max(risk, 2)
    if tool == "job_cancel":
        risk = min(risk, 1) if risk_profile <= 1 else risk
    if tool in ("fs_delete", "fs_truncate", "fs_move", "fs_rename", "fs_write_commit"):
        risk = max(risk, 2)
    return risk


def approve(tool: str, arguments: dict, profile: str, risk_profile: int, context: dict | None = None, backend: str = "usb") -> bool:
    risk_profile = effective_risk(tool, arguments, risk_profile)
    if risk_profile <= 0:
        return True
    if PROFILES.get(profile, 0) < risk_profile:
        return False
    if (
        backend == "fake"
        and os.environ.get("CAMERA_MCP_APPROVE") == "1"
        and os.environ.get("CAMERA_MCP_TEST") == "1"
    ):
        return True
    if os.path.exists("/dev/tty"):
        try:
            # Text mode "r+" needs a seekable file; a terminal is not one.
            with open("/dev/tty", "w", encoding="utf-8") as out, open("/dev/tty", encoding="utf-8") as tty:
                # Drop typeahead: a key pressed before this prompt (say a second
                # "y" for the previous one) must not approve an unseen call.
                try:
                    termios.tcflush(tty.fileno(), termios.TCIFLUSH)
                except (termios.error, OSError):
                    pass
                ctx = context or {}
                out.write(
                    f"Approve {tool} profile={profile} risk={risk_profile} "
                    f"device={ctx.get('serial')} path={ctx.get('path')} "
                    f"boot={ctx.get('boot_id')} build={ctx.get('ml_build')} "
                    f"args={json.dumps(arguments, separators=(',', ':'))}? [y/N] "
                )
                out.flush()
                ready, _, _ = select.select([tty], [], [], 50)
                if not ready:
                    return False
                ans = tty.readline().strip().lower()
                return ans == "y"
        except OSError:
            return False
    return False
