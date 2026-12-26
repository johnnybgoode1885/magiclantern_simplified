"""Restricted local artifact store."""
from __future__ import annotations

import fcntl
import functools
import hashlib
import json
import os
import re
import time
from pathlib import Path


def json_load(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))

ID_RE = re.compile(r"^[0-9a-f]{16,64}$")


def _locked(method):
    """The server and --register-artifact use the same folder: one at a time, with the current index."""
    @functools.wraps(method)
    def run(self, *args, **kwargs):
        if self._depth:
            return method(self, *args, **kwargs)
        with open(self.root / "index.lock", "a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            self._depth = 1
            try:
                self.reload()
                return method(self, *args, **kwargs)
            finally:
                self._depth = 0
    return run


class ArtifactStore:
    def __init__(self, root: Path | None = None, quota: int | None = None):
        self.root = Path(root or os.environ.get("CAMERA_MCP_ARTIFACTS", Path.home() / ".cache" / "camera-mcp"))
        self.root.mkdir(parents=True, exist_ok=True)
        os.chmod(self.root, 0o700)
        if quota is None:
            try:
                quota = int(os.environ.get("CAMERA_MCP_ARTIFACT_QUOTA", str(64 * 1024 * 1024)))
            except ValueError:
                quota = 64 * 1024 * 1024
        self.quota = max(1, quota)
        self.items: dict[str, dict] = {}
        self._depth = 0
        self._load_index()

    def reload(self) -> None:
        self.items.clear()
        self._load_index()

    def _index_path(self) -> Path:
        return self.root / "index.json"

    def _load_index(self) -> None:
        path = self._index_path()
        if not path.is_file() or path.is_symlink():
            return
        try:
            data = json_load(path)
        except Exception:
            return
        if isinstance(data, dict):
            for aid, info in data.items():
                try:
                    self._safe_id(aid)
                except KeyError:
                    continue
                if isinstance(info, dict) and (self.root / aid).is_file():
                    self.items[aid] = info

    def _save_index(self) -> None:
        path = self._index_path()
        tmp = self.root / "index.tmp"
        tmp.write_text(__import__("json").dumps(self.items), encoding="utf-8")
        os.chmod(tmp, 0o600)
        tmp.replace(path)

    def _prune(self) -> None:
        """Delete expired files of this store. Files registered by the operator have no expiry."""
        now = int(time.time())
        expired = [aid for aid, info in self.items.items()
                   if info.get("owned") is not False and info.get("expiry") and now > int(info["expiry"])]
        for aid in expired:
            try:
                self._path_for(aid).unlink(missing_ok=True)
            except (KeyError, OSError):
                continue
            self.items.pop(aid)
        if expired:
            self._save_index()

    @_locked
    def _used(self) -> int:
        self._prune()
        total = 0
        for aid, info in self.items.items():
            path = self.root / aid
            if path.is_file() and not path.is_symlink():
                total += path.stat().st_size
            else:
                total += int(info.get("size") or 0)
        return total

    def _safe_id(self, artifact_id: str) -> str:
        if not isinstance(artifact_id, str) or not ID_RE.match(artifact_id):
            raise KeyError(artifact_id)
        if "/" in artifact_id or "\\" in artifact_id or ".." in artifact_id or os.path.isabs(artifact_id):
            raise KeyError(artifact_id)
        return artifact_id

    def _path_for(self, artifact_id: str) -> Path:
        aid = self._safe_id(artifact_id)
        path = (self.root / aid).resolve()
        root = self.root.resolve()
        if path.parent != root:
            raise KeyError(artifact_id)
        if path.exists() and path.is_symlink():
            raise KeyError(artifact_id)
        return path

    @_locked
    def put(self, data: bytes, media_type: str, source: str) -> str:
        if self._used() + len(data) > self.quota:
            raise RuntimeError("artifact quota exceeded")
        digest = hashlib.sha256(data).hexdigest()
        aid = digest
        path = self.root / aid
        if path.exists() and path.is_symlink():
            raise RuntimeError("artifact path is a symlink")
        owned = True
        if aid in self.items and self.items[aid].get("owned") is False:
            owned = False
        path.write_bytes(data)
        os.chmod(path, 0o600)
        self.items[aid] = {
            "artifact_id": aid,
            "size": len(data),
            "sha256": digest,
            "media_type": media_type,
            "source": source,
            "expiry": int(time.time()) + 3600,
            "path": str(path),
            "owned": owned,
        }
        self._save_index()
        return aid

    @_locked
    def register_file(self, src: Path, media_type: str = "application/octet-stream") -> str:
        src = Path(src)
        if src.is_symlink() or not src.is_file():
            raise RuntimeError("registration requires a regular file")
        if src.stat().st_size > self.quota - self._used():
            raise RuntimeError("artifact quota exceeded")
        aid = self.put(src.read_bytes(), media_type, "operator")
        self.items[aid]["owned"] = False
        self.items[aid]["expiry"] = 0
        self._save_index()
        return aid

    @_locked
    def info(self, artifact_id: str) -> dict:
        self.reload()
        aid = self._safe_id(artifact_id)
        if aid not in self.items:
            raise KeyError(aid)
        info = self.items[aid]
        if info.get("expiry") and int(time.time()) > int(info["expiry"]):
            try:
                self._path_for(aid).unlink(missing_ok=True)
            except Exception:
                pass
            self.items.pop(aid, None)
            self._save_index()
            raise KeyError(aid)
        path = self._path_for(aid)
        if not path.is_file():
            raise KeyError(aid)
        return dict(info)

    def read(self, artifact_id: str, limit: int = 65536) -> bytes:
        info = self.info(artifact_id)
        data = self._path_for(info["artifact_id"]).read_bytes()
        return data[:limit]

    @_locked
    def release(self, artifact_id: str) -> None:
        info = self.info(artifact_id)
        if info.get("owned") is False:
            raise RuntimeError("operator-registered artifacts are not service-owned")
        self._path_for(info["artifact_id"]).unlink(missing_ok=True)
        self.items.pop(info["artifact_id"], None)
        self._save_index()
