"""Standard MCP stdio server for the camera service."""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import queue
import sys
import threading
import time
from pathlib import Path

from .approval import PROFILES, approve, effective_risk
from .artifacts import ArtifactStore
from .hmacgrant import camera_now, digest_args, make_grant
from .schema import check_arguments
from .transport import SimTransport, UsbTransport

PROTOCOL = "2025-11-25"
SUPPORTED = {"2025-11-25", "2025-06-18"}

HOST_TOOLS = {"artifact_info", "artifact_download", "artifact_upload", "artifact_release"}


def _no_dupes(pairs):
    out = {}
    for key, value in pairs:
        if key in out:
            raise ValueError("duplicate key")
        out[key] = value
    return out


def _is_request_id(value) -> bool:
    """JSON-RPC ids are strings or numbers; anything else cannot key the cancel sets."""
    return isinstance(value, (str, int, float)) and not isinstance(value, bool)


def load_schemas() -> list[dict]:
    path = Path(__file__).resolve().parents[1] / "protocol" / "tools.schema.json"
    return json.loads(path.read_text(encoding="utf-8"))["tools"]


class Server:
    def __init__(self, backend: str, profile: str, device: str | None, path: str | None):
        self.backend = backend
        self.profile = profile
        self.cancel_ids: set = set()
        self.inbox: queue.Queue = queue.Queue()
        self.schemas = load_schemas()
        self.by_name = {t["name"]: t for t in self.schemas}
        self.store = ArtifactStore()
        self.initialized = False
        self.client_ready = False
        self.issued: dict[str, dict] = {}
        self.uploads: dict[str, dict] = {}
        self.inflight: dict[int, int] = {}
        # Request ids read from stdin but not finished yet, so a cancel can still reach them.
        self.queued: set = set()
        self._cancel_lock = threading.Lock()
        if backend == "usb":
            self.tx = UsbTransport(serial=device, path=path)
        else:
            self.tx = SimTransport()
        self.hello = self.tx.connect()
        self.hello_mono = time.monotonic()
        self.op = 1
        self.audit: list[dict] = []

    def close(self) -> None:
        self.tx.close()

    def _write(self, obj: dict) -> None:
        sys.stdout.write(json.dumps(obj, separators=(",", ":")) + "\n")
        sys.stdout.flush()

    def _error(self, mid, code: int, message: str) -> None:
        self._write({"jsonrpc": "2.0", "id": mid, "error": {"code": code, "message": message}})

    def _result(self, mid, result) -> None:
        self._write({"jsonrpc": "2.0", "id": mid, "result": result})

    def _audit(self, tool: str, outcome: str, scope: str) -> None:
        rec = {
            "t": int(time.time()),
            "op": tool,
            "outcome": outcome,
            "scope": scope,
        }
        self.audit.append(rec)
        if len(self.audit) > 256:
            self.audit = self.audit[-256:]
        path = os.environ.get("CAMERA_MCP_AUDIT")
        if not path:
            return
        try:
            with open(path, "a", encoding="utf-8") as fh:
                fh.write(json.dumps(rec, separators=(",", ":")) + "\n")
            if os.path.getsize(path) > 256 * 1024:
                with open(path, "r", encoding="utf-8") as fh:
                    lines = fh.readlines()[-128:]
                with open(path, "w", encoding="utf-8") as fh:
                    fh.writelines(lines)
        except OSError:
            pass

    def handle(self, msg) -> None:
        if not isinstance(msg, dict):
            self._error(None, -32600, "invalid request")
            return
        if msg.get("jsonrpc") != "2.0":
            self._error(msg.get("id"), -32600, "invalid request")
            return
        method = msg.get("method")
        mid = msg.get("id")
        params = msg.get("params") or {}
        if not isinstance(params, dict):
            self._error(mid, -32602, "params must be an object")
            return
        if method == "initialize":
            version = params.get("protocolVersion", PROTOCOL)
            negotiated = version if version in SUPPORTED else PROTOCOL
            self.initialized = True
            self._result(mid, {
                "protocolVersion": negotiated,
                "capabilities": {"tools": {"listChanged": False}, "resources": {}},
                "serverInfo": {"name": "camera-mcp", "version": "1.0.0"},
            })
            return
        if method == "notifications/initialized":
            self.client_ready = True
            return
        if method == "notifications/cancelled":
            if not isinstance(params, dict):
                return
            req = params.get("requestId")
            if req in self.inflight and hasattr(self.tx, "call"):
                try:
                    self.tx.call(7, self.inflight[req], 0, 0, 0, b"")
                except Exception:
                    pass
            return
        if mid is None and method not in ("notifications/initialized", "notifications/cancelled"):
            return
        if not self.initialized and method != "ping":
            if mid is not None:
                self._error(mid, -32002, "server not initialized")
            return
        if self.initialized and not self.client_ready and method not in ("ping", "notifications/initialized"):
            if mid is not None:
                self._error(mid, -32002, "client not initialized")
            return
        if method == "ping":
            self._result(mid, {})
            return
        if method == "tools/list":
            cursor = params.get("cursor")
            try:
                if cursor is None or cursor == "":
                    start = 0
                elif not str(cursor).isdigit():
                    raise ValueError("invalid cursor")
                else:
                    start = int(cursor)
            except (TypeError, ValueError):
                self._error(mid, -32602, "invalid cursor")
                return
            catalog = self._camera_tools()
            page = catalog[start:start + 16]
            result = {"tools": page}
            if start + 16 < len(catalog):
                result["nextCursor"] = str(start + 16)
            self._result(mid, result)
            return
        if method == "tools/call":
            name = params.get("name")
            arguments = params.get("arguments") or {}
            if not isinstance(arguments, dict):
                self._error(mid, -32602, "arguments must be an object")
                return
            if mid in self.cancel_ids:
                self.cancel_ids.discard(mid)
                payload = {
                    "ok": False,
                    "error": {"code": "CANCELLED", "message": "request cancelled", "retryable": False, "outcome": "not_applied"},
                }
                self._result(mid, {
                    "content": [{"type": "text", "text": json.dumps(payload)}],
                    "structuredContent": payload,
                    "isError": True,
                })
                return
            if name not in self.by_name:
                self._error(mid, -32602, "unknown tool")
                return
            spec = self.by_name[name]
            schema_err = check_arguments(spec.get("inputSchema") or {}, arguments)
            if schema_err:
                payload = {
                    "ok": False,
                    "error": {
                        "code": "INVALID_ARGUMENT",
                        "message": schema_err,
                        "retryable": False,
                        "outcome": "not_applied",
                    },
                }
                self._audit(name, "invalid_argument", self.profile)
                self._result(mid, {
                    "content": [{"type": "text", "text": json.dumps(payload)}],
                    "structuredContent": payload,
                    "isError": True,
                })
                return
            risk = effective_risk(name, arguments, spec.get("profile", 0))
            if name == "artifact_download":
                risk = max(risk, 0)
            if not approve(name, arguments, self.profile, spec.get("profile", 0), {
                "serial": self.hello.get("serial"),
                "path": getattr(self.tx, "path", None),
                "boot_id": self.hello.get("boot_id"),
                "ml_build": self.hello.get("ml_build"),
            }, self.backend):
                need = effective_risk(name, arguments, spec.get("profile", 0))
                code = "PERMISSION_DENIED" if PROFILES.get(self.profile, 0) < need else "APPROVAL_REQUIRED"
                payload = {
                    "ok": False,
                    "error": {
                        "code": code,
                        "message": "operator approval required" if code == "APPROVAL_REQUIRED" else "operator profile does not allow this tool",
                        "retryable": False,
                        "outcome": "not_applied",
                    },
                }
                self._audit(name, code.lower(), self.profile)
                self._result(mid, {
                    "content": [{"type": "text", "text": json.dumps(payload)}],
                    "structuredContent": payload,
                    "isError": True,
                })
                return
            if name == "ml_update_begin":
                manifest = arguments.get("manifest")
                if isinstance(manifest, dict):
                    bad = False
                    for key, value in manifest.items():
                        if key in ("path", "file", "name") and isinstance(value, str):
                            if ".." in value or value.startswith("/") or "\\" in value:
                                bad = True
                    if bad:
                        payload = {
                            "ok": False,
                            "error": {"code": "INVALID_ARGUMENT", "message": "update manifest path rejected", "retryable": False, "outcome": "not_applied"},
                        }
                        self._result(mid, {
                            "content": [{"type": "text", "text": json.dumps(payload)}],
                            "structuredContent": payload,
                            "isError": True,
                        })
                        return
            if name in HOST_TOOLS:
                self.current_mid = mid
                self.inflight[mid] = mid
                try:
                    if mid in self.cancel_ids:
                        raise RuntimeError("cancelled")
                    host_result = self._host_tool(name, arguments)
                    outcome = "error" if isinstance(host_result, dict) and host_result.get("isError") else "ok"
                    self._audit(name, outcome, self.profile)
                    self._result(mid, host_result)
                finally:
                    self.inflight.pop(mid, None)
                    self.cancel_ids.discard(mid)
                return
            op_id = f"op-{self.op}"
            self.op += 1
            envelope = {"op_id": op_id, "profile": PROFILES.get(self.profile, 0)}
            if (
                risk >= 2
                or spec.get("profile", 0) >= 2
                or arguments.get("persist") is True
                or arguments.get("overwrite") is True
                or name == "ml_settings_save"
            ):
                raw_args = json.dumps(arguments, separators=(",", ":")).encode("utf-8")
                try:
                    envelope["grant"] = make_grant(
                        self.hello.get("boot_id", ""),
                        self.hello.get("lease_id", ""),
                        op_id,
                        name,
                        digest_args(raw_args),
                        int(self.hello.get("challenge", 0)),
                        PROFILES.get(self.profile, 0),
                        key=self.tx.grant_key if self.backend == "fake" else None,
                        now=camera_now(self.hello, self.hello_mono),
                    )
                except ValueError as exc:
                    self._error(mid, -32000, str(exc))
                    return
            try:
                self.inflight[mid] = getattr(self.tx, "req", 0)
                self.tx.cancel_check = lambda mid=mid: mid in self.cancel_ids
                reply = self.tx.rpc({
                    "jsonrpc": "2.0",
                    "id": mid,
                    "method": "tools/call",
                    "params": {"name": name, "arguments": arguments, "_mcp": envelope},
                })
                if isinstance(reply, dict) and reply.pop("_mcp_cancel_requested", False):
                    self.cancel_ids.discard(mid)
                    # Work may already have run; surface the camera body as outcome-unknown.
                    payload = {
                        "ok": False,
                        "error": {
                            "code": "OUTCOME_UNKNOWN",
                            "message": "cancel requested after the camera started the mutation",
                            "retryable": False,
                            "outcome": "unknown",
                        },
                        "cancelled_result": reply,
                    }
                    self._result(mid, {
                        "content": [{"type": "text", "text": json.dumps(payload)}],
                        "structuredContent": payload,
                        "isError": True,
                    })
                    return
            except Exception as exc:
                text = str(exc)
                if text == "cancelled":
                    self.cancel_ids.discard(mid)
                    payload = {
                        "ok": False,
                        "error": {"code": "CANCELLED", "message": "request cancelled", "retryable": False, "outcome": "unknown"},
                    }
                    self._result(mid, {
                        "content": [{"type": "text", "text": json.dumps(payload)}],
                        "structuredContent": payload,
                        "isError": True,
                    })
                    return
                if "16 KiB" in text or "exceeds" in text:
                    payload = {
                        "ok": False,
                        "error": {"code": "INVALID_ARGUMENT", "message": text, "retryable": False, "outcome": "not_applied"},
                    }
                    self._result(mid, {
                        "content": [{"type": "text", "text": json.dumps(payload)}],
                        "structuredContent": payload,
                        "isError": True,
                    })
                    return
                try:
                    self.hello = self.tx.reconnect()
                    self.hello_mono = time.monotonic()
                    self.issued.clear()
                    self.uploads.clear()
                except Exception:
                    pass
                payload = {
                    "ok": False,
                    "device_id": self.hello.get("serial"),
                    "boot_id": self.hello.get("boot_id"),
                    "error": {
                        "code": "OUTCOME_UNKNOWN" if spec.get("profile", 0) > 0 else "IO_ERROR",
                        "message": str(exc),
                        "retryable": False,
                        "outcome": "unknown" if spec.get("profile", 0) > 0 else "not_applied",
                    },
                }
                self._result(mid, {
                    "content": [{"type": "text", "text": json.dumps(payload)}],
                    "structuredContent": payload,
                    "isError": True,
                })
                return
            finally:
                self.inflight.pop(mid, None)
                self.cancel_ids.discard(mid)
                self.tx.cancel_check = None
            if "error" in reply:
                self._write(reply)
                return
            result = reply.get("result", reply)
            self._remember_handles(result)
            if name in ("fs_write_begin", "ram_write_begin", "ml_update_begin"):
                payload = result.get("structuredContent") if isinstance(result, dict) else None
                body = payload.get("result") if isinstance(payload, dict) and isinstance(payload.get("result"), dict) else payload
                if isinstance(body, dict) and isinstance(body.get("upload_id"), str) and body["upload_id"] in self.uploads:
                    declared = arguments.get("size", arguments.get("length", body.get("expected_size")))
                    if declared is not None:
                        try:
                            self.uploads[body["upload_id"]]["size"] = int(declared)
                        except (TypeError, ValueError):
                            pass
            outcome = "error" if isinstance(result, dict) and result.get("isError") else "ok"
            self._audit(name, outcome, self.profile)
            self._result(mid, result)
            return
        if method == "resources/list":
            resources = []
            device = self.hello.get("serial") or "device"
            self.store.reload()
            for aid, info in list(self.store.items.items()):
                if info.get("expiry") and int(__import__("time").time()) > int(info["expiry"]):
                    continue
                resources.append({
                    "uri": f"camera-mcp://{device}/artifacts/{aid}",
                    "name": aid,
                    "mimeType": info.get("media_type", "application/octet-stream"),
                })
            self._result(mid, {"resources": resources})
            return
        if method == "resources/read":
            uri = params.get("uri", "")
            device = str(self.hello.get("serial") or "device")
            prefix = f"camera-mcp://{device}/artifacts/"
            if not isinstance(uri, str) or not uri.startswith(prefix):
                self._error(mid, -32602, "invalid resource URI")
                return
            aid = uri[len(prefix):]
            try:
                info = self.store.info(aid)
                if int(info.get("size") or 0) > 65536:
                    self._result(mid, {"contents": [{
                        "uri": uri,
                        "mimeType": info.get("media_type", "application/octet-stream"),
                        "text": json.dumps({
                            "artifact_id": aid,
                            "size": info.get("size"),
                            "sha256": info.get("sha256"),
                            "truncated": True,
                        }),
                    }]})
                    return
                data = self.store.read(aid, 65536)
            except KeyError:
                self._error(mid, -32602, "unknown resource")
                return
            mime = info.get("media_type", "application/octet-stream")
            if mime.startswith("text/"):
                contents = {"uri": uri, "mimeType": mime, "text": data.decode("utf-8", "replace")}
            else:
                contents = {"uri": uri, "mimeType": mime, "blob": base64.b64encode(data).decode("ascii")}
            self._result(mid, {"contents": [contents]})
            return
        if mid is not None:
            self._error(mid, -32601, "method not found")

    def _remember_handles(self, result: dict) -> None:
        payload = result.get("structuredContent") if isinstance(result, dict) else None
        if not isinstance(payload, dict):
            return
        body = payload.get("result") if isinstance(payload.get("result"), dict) else payload
        if not isinstance(body, dict):
            return
        oid = body.get("object_id")
        if isinstance(oid, str) and (oid.startswith("obj-") or oid.startswith("art-")):
            size = body.get("handle_size")
            if size is None:
                size = body.get("size")
            if size is None:
                size = body.get("length")
            if size is None:
                size = 0
            try:
                size_n = int(size)
            except (TypeError, ValueError):
                size_n = 0
            handle = body.get("bulk_handle")
            self.issued[oid] = {
                "handle": int(handle) if handle is not None else self._parse_handle(oid),
                "generation": self._parse_generation(oid),
                "size": size_n,
                "boot_id": self.hello.get("boot_id"),
                "lease_id": self.hello.get("lease_id"),
            }
        uid = body.get("upload_id")
        if isinstance(uid, str) and uid.startswith("up-"):
            handle = body.get("bulk_handle")
            self.uploads[uid] = {
                "handle": int(handle) if handle is not None else self._parse_handle(uid),
                "generation": self._parse_generation(uid),
            }
        frame = body.get("frame")
        if isinstance(frame, str) and frame.startswith("art-"):
            size = body.get("handle_size")
            if size is None:
                size = body.get("size") or 0
            handle = body.get("bulk_handle")
            self.issued[frame] = {
                "handle": int(handle) if handle is not None else self._parse_handle(frame),
                "generation": self._parse_generation(frame),
                "size": int(size),
                "boot_id": self.hello.get("boot_id"),
                "lease_id": self.hello.get("lease_id"),
            }
        oid_art = body.get("object_id")
        if isinstance(oid_art, str) and oid_art.startswith("art-") and oid_art not in self.issued:
            size = body.get("handle_size")
            if size is None:
                size = body.get("size") or 0
            handle = body.get("bulk_handle")
            self.issued[oid_art] = {
                "handle": int(handle) if handle is not None else self._parse_handle(oid_art),
                "generation": self._parse_generation(oid_art),
                "size": int(size),
            }

    def _camera_tools(self) -> list[dict]:
        tools: list[dict] = []
        cursor = None
        for _ in range(32):
            params = {}
            if cursor:
                params["cursor"] = cursor
            try:
                reply = self.tx.rpc({
                    "jsonrpc": "2.0",
                    "id": 0,
                    "method": "tools/list",
                    "params": params,
                })
            except Exception:
                self.hello = self.tx.reconnect()
                self.hello_mono = time.monotonic()
                self.issued.clear()
                self.uploads.clear()
                reply = self.tx.rpc({
                    "jsonrpc": "2.0",
                    "id": 0,
                    "method": "tools/list",
                    "params": params,
                })
            if "error" in reply or "tools" not in reply.get("result", {}):
                raise RuntimeError("camera tools/list failed")
            result = reply.get("result", {})
            for t in result.get("tools", []):
                if t.get("name") in HOST_TOOLS and "(host)" not in t.get("description", ""):
                    t = dict(t)
                    t["description"] = t.get("description", "") + " (host)"
                tools.append(t)
            cursor = result.get("nextCursor")
            if not cursor:
                break
        seen = {t["name"] for t in tools}
        for t in self.schemas:
            if t.get("host") and t["name"] not in seen:
                tools.append({
                    "name": t["name"],
                    "description": t["description"] + " (host)",
                    "inputSchema": t["inputSchema"],
                    "annotations": t["annotations"],
                })
        return tools

    def _parse_handle(self, object_id: str) -> int:
        parts = object_id.split("-")
        if len(parts) < 3:
            raise ValueError("invalid object id")
        return int(parts[1])

    def _parse_generation(self, object_id: str) -> int:
        parts = object_id.split("-")
        if len(parts) < 3:
            raise ValueError("invalid object id")
        return int(parts[2])

    def _bulk_chunk(self) -> int:
        try:
            limit = int((self.hello or {}).get("limits", {}).get("bulk") or 4096)
        except (TypeError, ValueError, AttributeError):
            limit = 4096
        return max(512, min(limit, 65536))

    def _host_tool(self, name: str, arguments: dict) -> dict:
        try:
            if name == "artifact_info":
                result = self.store.info(arguments["artifact_id"])
                result.pop("path", None)
            elif name == "artifact_download":
                object_id = arguments["object_id"]
                if not (object_id.startswith("obj-") or object_id.startswith("art-")):
                    raise ValueError("object_id is not downloadable")
                if object_id not in self.issued:
                    raise KeyError("object_id was not issued by this session")
                meta = self.issued[object_id]
                handle = meta["handle"]
                if "size" not in meta:
                    raise RuntimeError("object size is required for download")
                if meta["generation"] != self._parse_generation(object_id):
                    raise ValueError("stale object generation")
                if meta.get("boot_id") and meta.get("boot_id") != self.hello.get("boot_id"):
                    raise ValueError("stale object generation")
                if meta.get("lease_id") and meta.get("lease_id") != self.hello.get("lease_id"):
                    raise ValueError("stale object generation")
                remaining = int(meta.get("size") or 0)
                if remaining > self.store.quota - self.store._used():
                    raise RuntimeError("artifact quota exceeded")
                chunks = []
                offset = 0
                while offset < remaining:
                    if getattr(self, "current_mid", None) in self.cancel_ids:
                        raise RuntimeError("cancelled")
                    want = min(self._bulk_chunk(), remaining - offset)
                    piece = self.tx.bulk_read(handle, offset, want)
                    if len(piece) < want and offset + len(piece) < remaining:
                        raise RuntimeError("short bulk read")
                    if not piece:
                        raise RuntimeError("short bulk read")
                    chunks.append(piece)
                    offset += len(piece)
                data = b"".join(chunks)
                if len(data) != remaining:
                    raise RuntimeError("download length mismatch")
                digest = hashlib.sha256(data).hexdigest()
                expected = meta.get("sha256")
                if expected and expected != digest:
                    raise RuntimeError("download digest mismatch")
                aid = self.store.put(data, "application/octet-stream", object_id)
                close_reply = self.tx.rpc({
                    "jsonrpc": "2.0",
                    "id": 0,
                    "method": "tools/call",
                    "params": {
                        "name": "fs_transfer_close",
                        "arguments": {"object_id": object_id},
                        "_mcp": {"op_id": f"op-{self.op}", "profile": PROFILES.get(self.profile, 0)},
                    },
                })
                self.op += 1
                if "error" in close_reply or close_reply.get("result", {}).get("isError") or "result" not in close_reply:
                    raise RuntimeError("transfer close failed")
                self.issued.pop(object_id, None)
                result = {"artifact_id": aid, "size": len(data), "sha256": digest}
            elif name == "artifact_upload":
                info = self.store.info(arguments["artifact_id"])
                data = self.store._path_for(info["artifact_id"]).read_bytes()
                if hashlib.sha256(data).hexdigest() != info.get("sha256"):
                    raise RuntimeError("artifact digest mismatch")
                upload_id = arguments["upload_id"]
                if upload_id not in self.uploads:
                    raise KeyError("upload_id was not issued by this session")
                meta = self.uploads[upload_id]
                if meta["generation"] != self._parse_generation(upload_id):
                    raise ValueError("stale upload generation")
                handle = meta["handle"]
                declared = meta.get("size")
                if declared is not None and int(declared) != len(data):
                    raise RuntimeError("upload length mismatch")
                offset = 0
                while offset < len(data):
                    if getattr(self, "current_mid", None) in self.cancel_ids:
                        raise RuntimeError("cancelled")
                    chunk = data[offset:offset + self._bulk_chunk()]
                    self.tx.bulk_write(handle, offset, chunk)
                    offset += len(chunk)
                status = self.tx.rpc({
                    "jsonrpc": "2.0",
                    "id": 0,
                    "method": "tools/call",
                    "params": {
                        "name": "fs_write_status",
                        "arguments": {"upload_id": upload_id},
                        "_mcp": {"profile": PROFILES.get(self.profile, 0)},
                    },
                })
                try:
                    received = status["result"]["structuredContent"]["result"]["received"]
                except Exception as exc:
                    raise RuntimeError("upload status unavailable") from exc
                if int(received) != len(data):
                    raise RuntimeError("upload length mismatch")
                if declared is not None and int(received) != int(declared):
                    raise RuntimeError("upload length mismatch")
                result = {
                    "uploaded": len(data),
                    "verified": int(received) if received is not None else offset,
                    "next_offset": offset,
                    "sha256": hashlib.sha256(data).hexdigest(),
                    "upload_id": upload_id,
                }
            else:
                self.store.release(arguments["artifact_id"])
                result = {"released": True}
            payload = {
                "ok": True,
                "device_id": self.hello.get("serial"),
                "boot_id": self.hello.get("boot_id"),
                "state_revision": 0,
                "result": result,
            }
            return {
                "content": [{"type": "text", "text": json.dumps(payload)}],
                "structuredContent": payload,
                "isError": False,
            }
        except Exception as exc:
            code = "NOT_FOUND"
            text = str(exc)
            if name == "artifact_download" and isinstance(arguments.get("object_id"), str):
                try:
                    self.tx.rpc({
                        "jsonrpc": "2.0",
                        "id": 0,
                        "method": "tools/call",
                        "params": {
                            "name": "fs_transfer_close",
                            "arguments": {"object_id": arguments["object_id"]},
                            "_mcp": {"op_id": f"op-{self.op}", "profile": PROFILES.get(self.profile, 0)},
                        },
                    })
                    self.op += 1
                    self.issued.pop(arguments["object_id"], None)
                except Exception:
                    pass
            if "quota" in text:
                code = "QUOTA_EXCEEDED"
            elif "BULK_" in text or "short" in text:
                code = "IO_ERROR"
            elif "stale" in text or "generation" in text:
                code = "STALE_HANDLE"
            elif text == "cancelled":
                code = "CANCELLED"
            if "session" in text or "PTP" in text or "broken" in text:
                try:
                    self.hello = self.tx.reconnect()
                    self.hello_mono = time.monotonic()
                    self.issued.clear()
                    self.uploads.clear()
                except Exception:
                    pass
            payload = {
                "ok": False,
                "device_id": self.hello.get("serial"),
                "boot_id": self.hello.get("boot_id"),
                "error": {"code": code, "message": "host tool failed", "retryable": False, "outcome": "not_applied"},
            }
            print(text, file=sys.stderr)
            return {
                "content": [{"type": "text", "text": json.dumps(payload)}],
                "structuredContent": payload,
                "isError": True,
            }

    def serve(self) -> None:
        def reader() -> None:
            stream = getattr(sys.stdin, "buffer", None)
            source = stream if stream is not None else sys.stdin
            for raw in source:
                if isinstance(raw, bytes):
                    try:
                        raw = raw.decode("utf-8")
                    except UnicodeDecodeError:
                        self.inbox.put(("parse", None))
                        continue
                if len(raw) > 65536:
                    self.inbox.put(("too_large", None))
                    continue
                line = raw.strip()
                if not line:
                    continue
                try:
                    msg = json.loads(line, object_pairs_hook=_no_dupes)
                except json.JSONDecodeError:
                    self.inbox.put(("parse", None))
                    continue
                except ValueError:
                    self.inbox.put(("dup", None))
                    continue
                if isinstance(msg, dict) and msg.get("method") == "notifications/cancelled":
                    params = msg.get("params")
                    if isinstance(params, dict):
                        req = params.get("requestId")
                        # Ignore late cancels: a finished id must not poison the next call.
                        # A queued call is still cancellable; an unhashable id is not an id.
                        if _is_request_id(req):
                            with self._cancel_lock:
                                if req in self.inflight or req in self.queued:
                                    self.cancel_ids.add(req)
                    continue
                if isinstance(msg, dict) and _is_request_id(msg.get("id")):
                    with self._cancel_lock:
                        self.queued.add(msg["id"])
                self.inbox.put(("msg", msg))
            self.inbox.put(("eof", None))

        threading.Thread(target=reader, daemon=True).start()
        while True:
            kind, msg = self.inbox.get()
            if kind == "eof":
                break
            if kind == "too_large":
                self._error(None, -32600, "request too large")
                continue
            if kind == "parse":
                self._error(None, -32700, "parse error")
                continue
            if kind == "dup":
                self._error(None, -32600, "duplicate key")
                continue
            try:
                self.handle(msg)
            except Exception as exc:
                mid = msg.get("id") if isinstance(msg, dict) else None
                print(str(exc), file=sys.stderr)
                self._error(mid, -32603, "internal error")
            finally:
                mid = msg.get("id") if isinstance(msg, dict) else None
                if _is_request_id(mid):
                    with self._cancel_lock:
                        self.queued.discard(mid)
                        self.cancel_ids.discard(mid)


def _serve_tcp(server: "Server", host: str, port: int) -> None:
    """Newline-delimited JSON-RPC front-door for agents (stdio alternative)."""
    import socket

    with socket.create_server((host, port), reuse_address=True) as sock:
        print(f"camera-mcp listening on {host}:{port}", file=sys.stderr)
        while True:
            conn, _addr = sock.accept()
            with conn:
                buf = b""
                while True:
                    chunk = conn.recv(65536)
                    if not chunk:
                        break
                    buf += chunk
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        line = line.strip()
                        if not line:
                            continue
                        try:
                            msg = json.loads(line.decode("utf-8"), object_pairs_hook=_no_dupes)
                        except Exception:
                            conn.sendall(b'{"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}}\n')
                            continue
                        out_q: list[str] = []

                        def _capture(obj: dict) -> None:
                            out_q.append(json.dumps(obj, separators=(",", ":")) + "\n")

                        old_write = server._write
                        server._write = _capture  # type: ignore[method-assign]
                        try:
                            server.handle(msg)
                        except Exception as exc:
                            print(str(exc), file=sys.stderr)
                            mid = msg.get("id") if isinstance(msg, dict) else None
                            _capture({"jsonrpc": "2.0", "id": mid, "error": {"code": -32603, "message": "internal error"}})
                        finally:
                            server._write = old_write  # type: ignore[method-assign]
                        for piece in out_q:
                            conn.sendall(piece.encode("utf-8"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="camera-mcp")
    parser.add_argument("--device", default=None, help="camera serial")
    parser.add_argument("--path", default=None, help="USB bus:address")
    parser.add_argument("--profile", default="read-only", choices=sorted(PROFILES))
    parser.add_argument("--backend", default="usb", choices=["fake", "usb"])
    parser.add_argument("--listen", default=None, help="host:port TCP JSON-RPC lines for agents (optional; stdio is default)")
    parser.add_argument("--register-artifact", default=None, help="register a local file and print its artifact id")
    args = parser.parse_args(argv)
    if args.register_artifact:
        store = ArtifactStore()
        print(store.register_file(Path(args.register_artifact)))
        return 0
    server = Server(args.backend, args.profile, args.device, args.path)
    try:
        if args.listen:
            host, _, port_s = args.listen.rpartition(":")
            if not host:
                host = "127.0.0.1"
            if host not in ("127.0.0.1", "localhost", "::1"):
                print(
                    "refusing --listen on non-loopback host; use 127.0.0.1 or ::1",
                    file=sys.stderr,
                )
                return 2
            _serve_tcp(server, host, int(port_s))
        else:
            server.serve()
    finally:
        server.close()
    return 0
