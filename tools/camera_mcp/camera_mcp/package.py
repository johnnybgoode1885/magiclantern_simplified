"""Make a signed package for ml_update_begin.

    python3 -m camera_mcp.package --boot-id BOOT --build-id BUILD -o OUT FILE...

FILE is one or more ML modules, rawprobe.mo alone, or autoexec.bin with
5D4_133.sym and any modules of the same build. camera_info gives boot_id and
ml_build. The package works once, until the camera restarts. The key is read
from CAMERA_MCP_GRANT_KEY_FILE and is never printed or stored.
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import re
import struct
import sys
import time
from pathlib import Path

from .hmacgrant import session_key

CORE, SYMBOLS, PROBE = "autoexec.bin", "5d4_133.sym", "rawprobe.mo"
FILE_LIMIT = 512 * 1024 - 13
PACKAGE_LIMIT = 1024 * 1024


def core_build_id(core: bytes, symbols: bytes) -> str:
    """Read the core's build ID through the symbol file, which fails unless they match."""
    try:
        address = {name: int(value, 16) for value, name in
                   (line.split() for line in symbols.decode("ascii").splitlines() if line.strip())}
        date, build, version = (address[name] for name in ("build_date", "build_id", "build_version"))
    except (UnicodeDecodeError, ValueError, KeyError):
        raise ValueError("5D4_133.sym is not a usable symbol file") from None
    for match in re.finditer(rb"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d UTC\0", core):
        base = match.start() - date
        if base + min(build, version) < 0:
            continue
        ident = core[base + build:].split(b"\0", 1)[0]
        if core[base + version:].split(b"\0", 1)[0].endswith(b"5D4.133") and re.fullmatch(rb"[ -~]{1,47}", ident):
            return ident.decode("ascii").strip()
    raise ValueError("autoexec.bin and 5D4_133.sym are not from the same 5D4.133 build")


def build(files: dict[str, bytes], boot_id: str, build_id: str, key: bytes, created_ms: int | None = None) -> bytes:
    files = {name.lower(): data for name, data in files.items()}
    modules = sorted(name for name in files if name not in (CORE, SYMBOLS))
    to_build = build_id
    if CORE in files or SYMBOLS in files:
        if not (CORE in files and SYMBOLS in files):
            raise ValueError("autoexec.bin and 5D4_133.sym must be packaged together")
        kind = "bundle" if modules else "core"
        to_build = core_build_id(files[CORE], files[SYMBOLS])
        order = [SYMBOLS, *modules, CORE]
    else:
        kind = "probe" if modules == [PROBE] else "module"
        order = modules
    if PROBE in modules and kind != "probe":
        raise ValueError("rawprobe.mo must be packaged alone")
    if not 1 <= len(order) <= 8:
        raise ValueError("a package holds one to eight files")
    for name in modules:
        if not re.fullmatch(r"[a-z0-9][a-z0-9_]{0,7}\.mo", name) or files[name][:7] != b"\x7fELF\x01\x01\x01":
            raise ValueError(f"{name} is not an ML module with a name of at most eight characters")
    if not boot_id or not build_id or build_id == "*":
        raise ValueError("boot_id and build_id must come from camera_info")
    entries = []
    for name in order:
        if not 0 < len(files[name]) <= FILE_LIMIT:
            raise ValueError(f"{name} is empty or larger than {FILE_LIMIT} bytes")
        path = "AUTOEXEC.BIN" if name == CORE else "ML/MODULES/" + name.upper()
        entries.append({"path": path, "size": str(len(files[name])),
                        "sha256": hashlib.sha256(files[name]).hexdigest()})
    payload = b"".join(files[name] for name in order)
    manifest = json.dumps({
        "schema_version": 1, "kind": kind, "platform": "5D4.133", "canon_firmware": "1.3.3",
        "from_build_ids": [build_id.strip()], "to_build_id": to_build, "module_abi": "module-8",
        "config_schema_version": 1, "boot_id": boot_id,
        "created_ms": f"{int(time.time() * 1000) if created_ms is None else created_ms:013d}",
        "total_bytes": str(len(payload)), "files": entries,
        "signature": {"algorithm": "HMAC-SHA256", "key_id": "grant"},
    }, separators=(",", ":")).encode("ascii")
    body = b"MLPK1\n" + struct.pack("<I", len(manifest)) + manifest + struct.pack("<I", len(payload)) + payload
    if len(body) + 32 > PACKAGE_LIMIT:
        raise ValueError("the package is larger than 1 MiB")
    return body + hmac.new(key, body, hashlib.sha256).digest()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--boot-id", required=True)
    parser.add_argument("--build-id", required=True, help="ml_build of the running core")
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("files", type=Path, nargs="+")
    args = parser.parse_args()
    try:
        files = {path.name.lower(): path.read_bytes() for path in args.files}
        if len(files) != len(args.files):
            raise ValueError("two files have the same name")
        package = build(files, args.boot_id, args.build_id, session_key())
        with open(args.output, "xb") as stream:
            stream.write(package)
    except (OSError, ValueError) as error:
        print(f"package: {error}", file=sys.stderr)
        return 1
    size = struct.unpack_from("<I", package, 6)[0]
    manifest = json.loads(package[10:10 + size])
    print(json.dumps({"kind": manifest["kind"], "total_bytes": str(len(package)),
                      "sha256": hashlib.sha256(package).hexdigest(), "files": manifest["files"]}, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
