"""Operator grants bound to boot, lease, operation, tool, digest, challenge and profile."""
from __future__ import annotations

import hashlib
import hmac
import os
import secrets
import time

_grant_counter = secrets.randbelow(1_000_000_000) + 1

def session_key() -> bytes:
    path = os.environ.get("CAMERA_MCP_GRANT_KEY_FILE")
    if not path:
        raise ValueError("Set CAMERA_MCP_GRANT_KEY_FILE to the operator key file")
    try:
        with open(path, "rb") as stream:
            key = stream.read(33)
    except OSError:
        raise ValueError("Cannot read the operator grant key file") from None
    if len(key) != 32 or not any(key):
        raise ValueError("Expected a nonzero 32-byte operator grant key")
    return key


def digest_args(raw: bytes) -> str:
    return hashlib.sha256(raw).hexdigest()


def camera_now(hello: dict | None, hello_mono: float | None = None) -> int | None:
    """Estimate current camera wall clock from HELLO ``camera_unix_time``.

    Adds host monotonic elapsed since HELLO so grants stay valid for a long
    session. Returns None when the camera did not report a usable clock.
    """
    if not hello:
        return None
    base = hello.get("camera_unix_time", hello.get("unix_time"))
    if base is None:
        return None
    try:
        value = int(base)
    except (TypeError, ValueError):
        return None
    if value <= 0:
        return None
    if hello_mono is None:
        return value
    elapsed = int(time.monotonic() - float(hello_mono))
    if elapsed < 0:
        elapsed = 0
    return value + elapsed


def make_grant(
    boot_id: str,
    lease_id: str,
    op_id: str,
    tool: str,
    digest: str,
    challenge: int = 0,
    profile: int = 0,
    key: bytes | None = None,
    now: int | None = None,
) -> str:
    """Build a grant. ``now`` must track the camera wall clock (HELLO
    ``camera_unix_time`` plus elapsed). Host UTC is only a fallback when the
    camera did not report a clock.
    """
    global _grant_counter
    base = int(now) if now and int(now) > 0 else int(time.time())
    expiry = base + 60
    counter = _grant_counter
    _grant_counter += 1
    msg = (
        f"{boot_id}|{lease_id}|{op_id}|{tool}|{digest}|{int(challenge)}|{int(profile)}"
        f"|{expiry}|{counter}"
    ).encode("utf-8")
    mac = hmac.new(session_key() if key is None else key, msg, hashlib.sha256).hexdigest()
    return f"{mac}:{expiry}:{counter}"
