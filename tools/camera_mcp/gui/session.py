"""Local operator session over the camera MCP wire transport."""
from __future__ import annotations

import json
import sys
import threading
import time
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from camera_mcp.approval import PROFILES
from camera_mcp.hmacgrant import camera_now, digest_args, make_grant
from camera_mcp.transport import SimTransport, UsbTransport


class SharedUsb(UsbTransport):
    """Serialize each complete PTP command, including both data phases."""
    EVENT_MODE = True

    def __init__(self, **kw):
        self.wire = threading.Lock()
        self.kept: list[bytes] = []     # events for CanonRemote.poll()
        super().__init__(**kw)

    def call(self, *args, **kw):
        with self.wire:
            return super().call(*args, **kw)

    def keep_events(self, data):
        if len(data) > 8:               # 8 bytes only mark the end of the list
            self.kept.append(data)


class CameraSession:
    """Talks to the camera (or fake) the same way camera-mcp does, for a local GUI."""

    def __init__(
        self,
        backend: str = "fake",
        profile: str = "control",
        device: str | None = None,
        path: str | None = None,
        auto_grant: bool = True,
    ):
        self.backend = backend
        self.profile = profile
        self.device = device
        self.path = path
        self.auto_grant = auto_grant
        self.tx: SimTransport | UsbTransport | None = None
        self.hello: dict[str, Any] = {}
        self.hello_mono: float | None = None
        self.op = 1
        self._lock = threading.RLock()
        self.stream_id: str | None = None
        self._log: list[str] = []

    def connect(self) -> dict[str, Any]:
        with self._lock:
            self.close()
            if self.backend == "usb":
                self.tx = SharedUsb(serial=self.device, path=self.path)
            else:
                self.tx = SimTransport()
            self.hello = self.tx.connect()
            self.hello_mono = time.monotonic()
            self._note(f"connected backend={self.backend} boot={self.hello.get('boot_id')}")
            return dict(self.hello)

    def renew(self) -> None:
        """Ask for a new lease. The camera ends one after 60 s without an MCP call."""
        with self._lock:
            if self.tx is not None and not getattr(self.tx, "broken", False):
                self.stream_id = None
                self.hello = self.tx.connect()
                self.hello_mono = time.monotonic()
                self._note("lease renewed")

    def close(self) -> None:
        with self._lock:
            try:
                self.close_stream()
            except Exception:
                pass
            if self.tx is not None:
                try:
                    self.tx.close()
                except Exception:
                    pass
            self.tx = None
            self.stream_id = None

    def _note(self, msg: str) -> None:
        line = f"{time.strftime('%H:%M:%S')} {msg}"
        self._log.append(line)
        if len(self._log) > 400:
            self._log = self._log[-300:]

    def logs(self) -> list[str]:
        return list(self._log)

    def call_tool(self, name: str, arguments: dict | None = None, *, grant: bool | None = None) -> dict[str, Any]:
        """A RAW standby needs seconds to end, the longest while it is still starting. The camera ran nothing
        until then, so ask again."""
        end = time.monotonic() + 40
        while True:
            reply = self._call_tool(name, arguments, grant=grant)
            error = reply["error"]
            if not (isinstance(error, dict) and str(error.get("message")).startswith("RAW standby is ending")
                    and time.monotonic() < end):
                return reply
            time.sleep(.25)

    def _call_tool(self, name: str, arguments: dict | None = None, *, grant: bool | None = None,
                   renewed: bool = False) -> dict[str, Any]:
        arguments = arguments or {}
        if self.tx is None:
            raise RuntimeError("not connected")
        with self._lock:
            op_id = f"gui-{self.op}"
            self.op += 1
            profile_n = PROFILES.get(self.profile, 0)
            envelope: dict[str, Any] = {"op_id": op_id, "profile": profile_n}
            use_grant = self.auto_grant if grant is None else grant
            if use_grant and profile_n > 0:
                raw = json.dumps(arguments, separators=(",", ":")).encode("utf-8")
                envelope["grant"] = make_grant(
                    self.hello.get("boot_id", ""),
                    self.hello.get("lease_id", ""),
                    op_id,
                    name,
                    digest_args(raw),
                    int(self.hello.get("challenge", 0)),
                    profile_n,
                    # The simulator signs with its own per-process key, not the operator file.
                    key=getattr(self.tx, "grant_key", None) if self.backend != "usb" else None,
                    now=camera_now(self.hello, self.hello_mono),
                )
            try:
                reply = self.tx.rpc(
                    {
                        "jsonrpc": "2.0",
                        "id": self.op,
                        "method": "tools/call",
                        "params": {"name": name, "arguments": arguments, "_mcp": envelope},
                    }
                )
            except RuntimeError as error:
                # The camera refused the request because the lease ran out. It ran nothing, so send it once more.
                if renewed or str(error) != "SUBMIT failed 0x2002":
                    raise
                self.renew()
                return self._call_tool(name, arguments, grant=grant, renewed=True)
            if "error" in reply:
                self._note(f"{name} rpc-error {reply['error']}")
                return {"ok": False, "error": reply["error"], "result": None}
            result = reply.get("result", {})
            sc = result.get("structuredContent") if isinstance(result, dict) else None
            body = sc.get("result") if isinstance(sc, dict) and "result" in sc else sc
            if isinstance(result, dict) and result.get("isError"):
                err = (sc or {}).get("error") if isinstance(sc, dict) else None
                self._note(f"{name} error {err or sc}")
                return {"ok": False, "error": err or sc, "result": body}
            self._note(f"{name} ok")
            return {"ok": True, "error": None, "result": body if body is not None else result}

    def bulk_read(self, handle: int, size: int) -> bytes:
        if self.tx is None:
            raise RuntimeError("not connected")
        with self._lock:
            chunks: list[bytes] = []
            offset = 0
            while offset < size:
                want = min(int(self.hello["limits"]["bulk"]), 65536, size - offset)
                piece = self.tx.bulk_read(handle, offset, want)
                if len(piece) < want and offset + len(piece) < size:
                    raise RuntimeError("short bulk read")
                if not piece:
                    raise RuntimeError("short bulk read")
                chunks.append(piece)
                offset += len(piece)
            data = b"".join(chunks)
            if len(data) != size:
                raise RuntimeError("short bulk read")
            return data

    def fetch_preview_bytes(self) -> tuple[bytes, dict[str, Any]]:
        """Pull one LV frame and return raw bytes plus metadata."""
        if not self.stream_id:
            opened = self.call_tool("liveview_stream_open", {"max_fps": 2})
            if not opened["ok"] and "rate limited" in str(opened["error"]):
                return b"", {}
            if not opened["ok"]:
                # Camera and fake accept only yuv (or omitted).
                fr = self.call_tool("liveview_frame", {})
                if not fr["ok"]:
                    raise RuntimeError(str(fr["error"]))
                meta = fr["result"] or {}
                handle = int(meta.get("bulk_handle") or 0)
                size = int(meta.get("size") or meta.get("handle_size") or 0)
                data = self.bulk_read(handle, size) if handle and size else b""
                return data, meta
            self.stream_id = (opened["result"] or {}).get("stream_id")
        nxt = self.call_tool(
            "liveview_stream_next",
            {"stream_id": self.stream_id, "timeout_ms": 500},
        )
        if not nxt["ok"]:
            if "rate limited" in str(nxt["error"]):
                return b"", {}      # this frame only, the stream is still open
            self.stream_id = None
            raise RuntimeError(str(nxt["error"]))
        meta = nxt["result"] or {}
        if meta.get("timeout") or meta.get("throttled"):
            return b"", meta
        handle = int(meta.get("bulk_handle") or 0)
        size = int(meta.get("size") or meta.get("handle_size") or 0)
        data = self.bulk_read(handle, size) if handle and size else b""
        return data, meta

    def close_stream(self) -> None:
        if self.stream_id:
            try:
                self.call_tool("liveview_stream_close", {"stream_id": self.stream_id})
            except Exception:
                pass
            self.stream_id = None
