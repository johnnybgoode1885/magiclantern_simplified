"""Operator grants bound to boot, lease, operation, tool, digest, challenge and profile."""
from __future__ import annotations

import hashlib
import hmac
import os
import secrets
import time

_grant_counter = secrets.randbelow(1_000_000_000) + 1

DEV_KEY = b"5d4-mcp-dev-session-key-0001xxxx"


def session_key() -> bytes:
    return DEV_KEY


def digest_args(raw: bytes) -> str:
    return hashlib.sha256(raw).hexdigest()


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
    """`now` is the camera's clock (see HELLO unix_time); the camera RTC is
    usually local time, so host UTC would put the expiry outside its window."""
    global _grant_counter
    expiry = int(now if now is not None else time.time()) + 60
    counter = _grant_counter
    _grant_counter += 1
    msg = (
        f"{boot_id}|{lease_id}|{op_id}|{tool}|{digest}|{int(challenge)}|{int(profile)}"
        f"|{expiry}|{counter}"
    ).encode("utf-8")
    mac = hmac.new(key or session_key(), msg, hashlib.sha256).hexdigest()
    return f"{mac}:{expiry}:{counter}"
