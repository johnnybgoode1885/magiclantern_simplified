#!/usr/bin/env python3
"""Read-only file listing/download from the 5D4 over USB.

Canon files (standard PTP; Canon's object list hides .MLV files):
  5d4_ptp_fetch.py --list [--pattern '*.MOV']
  5d4_ptp_fetch.py --get NAME|HANDLE --out DIR

Recorded MLV files (needs rawusb.mo with MLV support, capability bit 128):
  5d4_ptp_fetch.py --mlv-list
  5d4_ptp_fetch.py --mlv-get INDEX --out DIR    all pieces of the take

No camera files are written. Combined bridges use a temporary read-only
Files session, resume .part files and hash locally. --legacy-crc requests
the slower per-chunk camera CRC path used by older bridges.
"""
import argparse
import fnmatch
import struct
import sys
import zlib
from pathlib import Path

import usb.core
import usb.util


class PTP:
    def __init__(self):
        found = [(c, i) for c in usb.core.find(find_all=True, idVendor=0x04A9)
                 for i in c.get_active_configuration()
                 if (i.bInterfaceClass, i.bAlternateSetting) == (6, 0)]
        if len(found) != 1:
            raise RuntimeError("connect exactly one Canon camera in PTP mode")
        self.dev, intf = found[0]
        self.number = intf.bInterfaceNumber
        eps = [e for e in intf if usb.util.endpoint_type(e.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK]
        self.inp, = [e for e in eps if e.bEndpointAddress & 0x80]
        self.out, = [e for e in eps if not e.bEndpointAddress & 0x80]
        usb.util.claim_interface(self.dev, self.number)
        self.tid = 0
        code, _ = self.call(0x1002, 1, tid=0)
        if code not in (0x2001, 0x201E):
            raise RuntimeError(f"OpenSession: {code:#06x}")

    def close(self):
        try:
            self.call(0x1003)
        finally:
            usb.util.release_interface(self.dev, self.number)
            usb.util.dispose_resources(self.dev)

    def call(self, opcode, *params, tid=None, sink=None):
        if tid is None:
            self.tid += 1
            tid = self.tid
        cmd = struct.pack("<IHHI" + "I" * len(params), 12 + 4 * len(params), 1, opcode, tid, *params)
        self.out.write(cmd, timeout=2000)
        data = bytearray()
        while True:
            chunk = bytes(self.inp.read(1 << 20, timeout=30000))
            length, kind, code, _ = struct.unpack_from("<IHHI", chunk)
            if kind == 3:
                self.last_params = struct.unpack_from(f"<{(length - 12) // 4}I", chunk, 12)
                return code, data
            # data container: stream the rest
            remaining = length - len(chunk)
            payload = chunk[12:]
            if sink:
                sink(payload)
            else:
                data += payload
            while remaining > 0:
                part = bytes(self.inp.read(min(1 << 20, max(remaining, 512)), timeout=30000))
                remaining -= len(part)
                if sink:
                    sink(part)
                else:
                    data += part
            # response container follows


def ptp_string(buf, off):
    n = buf[off]
    s = buf[off + 1: off + 1 + 2 * n].decode("utf-16-le").rstrip("\0")
    return s, off + 1 + 2 * n


def objects(ptp):
    code, data = ptp.call(0x1004)
    sids = struct.unpack_from(f"<{struct.unpack_from('<I', data)[0]}I", data, 4)
    for sid in sids:
        code, data = ptp.call(0x1007, sid, 0, 0)
        if code != 0x2001:
            continue
        count = struct.unpack_from("<I", data)[0]
        for handle in struct.unpack_from(f"<{count}I", data, 4):
            code, info = ptp.call(0x1008, handle)
            if code != 0x2001:
                continue
            fmt = struct.unpack_from("<H", info, 4)[0]
            size = struct.unpack_from("<I", info, 8)[0]
            name, off = ptp_string(info, 52)
            _, off = ptp_string(info, off)
            mtime, _ = ptp_string(info, off)
            yield dict(handle=handle, storage=sid, name=name, size=size, format=fmt, mtime=mtime)


RAWUSB_OPCODE = 0xA1E9
RAWUSB_CAPABILITIES = 0x5241570F
RAWUSB_MLV_LIST = 0x52415730
RAWUSB_MLV_CHUNK = 0x46000000
MLV_CHUNK_BYTES = 1 << 20


def rawusb_check(ptp):
    code, _ = ptp.call(RAWUSB_OPCODE, RAWUSB_CAPABILITIES)
    params = ptp.last_params
    if code != 0x2001 or len(params) < 2 or params[0] != RAWUSB_CAPABILITIES or not params[1] & 128:
        raise RuntimeError("load the rawusb.mo with MLV download support first")


RAWUSB_GEOMETRY = 0x52415731
CHANNELS = ("MEM1 WR2 (lv_raw)", "EDMAC 8 (14-bit Bayer)", "EDMAC 22 (Pepper RAW12)", "EDMAC 41 (Pepper read)")


def geometry(ptp):
    """Read-only: which Bayer DMA paths run in the current mode, and their sizes."""
    code, _ = ptp.call(RAWUSB_OPCODE, RAWUSB_CAPABILITIES)
    if code != 0x2001 or not ptp.last_params[1] & 256:
        raise RuntimeError("restart the camera to load the rawusb.mo with geometry support")
    code, data = ptp.call(RAWUSB_OPCODE, RAWUSB_GEOMETRY)
    if code != 0x2001 or len(data) != 34 * 4:
        raise RuntimeError(f"geometry failed: {code:#06x}")
    w = struct.unpack("<34I", data)
    res = {0: "1080p", 1: "720p", 2: "480p", 3: "4K"}.get(w[1], w[1])
    print(f"mode: resolution={res} ({w[1]}) fps={w[2]} live_view={w[3]} recording={w[4]} movie={w[5]}")
    a, b = w[6:20], w[20:34]
    dt = (b[0] - a[0]) & 0xffffffff
    print(f"Bayer callbacks: {(b[1] - a[1]) & 0xffffffff} in {dt} ms")
    for i, name in enumerate(CHANNELS):
        sa, geo, la = a[2 + 3 * i: 5 + 3 * i]
        sb, geo2, lb = b[2 + 3 * i: 5 + 3 * i]
        rows, pitch = (geo >> 16) + 1, geo & 0xffff
        info = f"{rows} rows x {pitch} B/row = {rows * pitch} B; {pitch * 2 // 3} px at 12-bit, {pitch * 8 // 14} px at 14-bit"
        moving = "live ptr moving" if la != lb else "live ptr idle"
        print(f"{name:26s} shadow {sa:#010x}->{sb:#010x} geo {geo:#010x}/{geo2:#010x} ({info}); {moving}")
    return w


RAWUSB_CH8_FRAME = 0x52415732


def ch8_frame(ptp, out):
    """Read-only: save one EDMAC 8 Bayer buffer (may be torn) plus its geometry."""
    code, _ = ptp.call(RAWUSB_OPCODE, RAWUSB_CAPABILITIES)
    if code != 0x2001 or not ptp.last_params[1] & 512:
        raise RuntimeError("restart the camera to load the rawusb.mo with frame grab support")
    code, data = ptp.call(RAWUSB_OPCODE, RAWUSB_CH8_FRAME)
    p = ptp.last_params
    if code != 0x2001 or len(p) < 4 or p[0] != len(data):
        raise RuntimeError(f"frame grab failed: {code:#06x} (Live View must be on, not recording)")
    geo, addr = p[2], p[3]
    rows, pitch = (geo >> 16) + 1, geo & 0xffff
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    print(f"{out}: {len(data)} bytes, {rows} rows x {pitch} B/row, buffer {addr:#010x}")


REC_LOGS = {8: "RAW4K.LOG", 9: "RAW4K.CSV", 10: "FHDPOLL.CSV"}


def rec_logs(ptp, out):
    """Download the RAW recorder's session logs (rawusb trace pages 8-10)."""
    out.mkdir(parents=True, exist_ok=True)
    for index, name in REC_LOGS.items():
        code, data = ptp.call(RAWUSB_OPCODE, 0x52415710 + index)
        p = ptp.last_params
        if code != 0x2001 or len(p) < 2 or p[0] != len(data) or zlib.crc32(data) != p[1]:
            print(f"{name}: unavailable ({code:#06x})")
            continue
        (out / name).write_bytes(data)
        print(f"{out / name}: {len(data)} bytes")


def mlv_list(ptp):
    code, data = ptp.call(RAWUSB_OPCODE, RAWUSB_MLV_LIST)
    if code != 0x2001:
        raise RuntimeError(f"MLV list failed: {code:#06x} (camera recording or busy?)")
    files = []
    for line in data.decode("ascii", "replace").splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3:
            # An older rawusb.mo printed the size as a literal "u" (no %u support).
            size = parts[1].lstrip("-")
            files.append((int(parts[0]), int(parts[1]) & 0xffffffff if size.isdigit() else None, parts[2]))
    return files


def mlv_get(ptp, index, out):
    files = {i: (size, path) for i, size, path in mlv_list(ptp)}
    if index not in files:
        raise RuntimeError(f"no MLV with index {index}")
    size, path = files[index]
    if size == 0:
        raise RuntimeError(f"{path}: the camera could not read the size")
    out.mkdir(parents=True, exist_ok=True)
    dest = out / path.replace(":", "").replace("/", "_")
    chunks = (size + MLV_CHUNK_BYTES - 1) // MLV_CHUNK_BYTES if size is not None else 0x10000
    if chunks > 0x10000:
        raise RuntimeError("file too large for the chunk index")
    def read(pos, _):
        for _ in range(3):
            code, data = ptp.call(RAWUSB_OPCODE, RAWUSB_MLV_CHUNK | index << 16 | pos // MLV_CHUNK_BYTES)
            p = ptp.last_params
            if code == 0x2001 and len(p) >= 2 and p[0] == len(data) and zlib.crc32(data) == p[1]:
                return data
        raise RuntimeError(f"{path}: cannot compare with {dest}")

    if already_here(dest, size, MLV_CHUNK_BYTES, read):
        return dest
    partial, f = new_partial(dest)
    with f:
        for chunk in range(chunks):
            for attempt in range(3):
                code, data = ptp.call(RAWUSB_OPCODE, RAWUSB_MLV_CHUNK | index << 16 | chunk)
                p = ptp.last_params
                if code == 0x2001 and len(p) >= 2 and p[0] == len(data) and zlib.crc32(data) == p[1]:
                    break
                if size is None and chunk and code != 0x2001:
                    break   # unknown size: past the end
            else:
                raise RuntimeError(f"chunk {chunk} failed: {code:#06x}")
            if code != 0x2001:
                break
            f.write(data)
            print(f"\r{path}: {chunk + 1} MiB", end="", file=sys.stderr, flush=True)
            if len(data) < MLV_CHUNK_BYTES:
                break
    print(file=sys.stderr)
    if size is not None and partial.stat().st_size != size:
        raise RuntimeError(f"size mismatch: {partial.stat().st_size} != {size}")
    publish(partial, dest)
    return dest


def already_here(dest, size, step, read):
    """True if dest is a finished download of this file: same size, start and end."""
    if not dest.exists():
        return False
    if size is None or dest.stat().st_size != size:
        raise FileExistsError(dest)
    with dest.open("rb") as f:
        for pos in sorted({0, (size - 1) // step * step}):
            f.seek(pos)
            want = min(step, size - pos)
            if read(pos, want) != f.read(want):
                raise FileExistsError(dest)
    print(f"{dest} is already complete", file=sys.stderr)
    return True


def new_partial(dest):
    """Open a new incomplete file without touching an older one."""
    for n in range(100):
        partial = dest.with_name(f"{dest.name}.{n}.part" if n else dest.name + ".part")
        try:
            return partial, partial.open("xb")
        except FileExistsError:
            continue
    raise RuntimeError(f"too many incomplete files of {dest}")


def publish(partial, dest):
    """Give a complete download its final name, without replacing a file."""
    import os
    try:
        os.link(partial, dest)
    except FileExistsError:
        raise
    except OSError:     # FAT32 and exFAT have no hard links
        # Take the name first. This fails if the file exists.
        os.close(os.open(dest, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o644))
        os.replace(partial, dest)
    else:
        partial.unlink()


def take_pieces(entries, index):
    """All files of the take that this clip belongs to: .MLV, .M00, .M01..."""
    if index not in entries:
        raise RuntimeError("unknown clip index")
    stem = entries[index][0].rpartition(".")[0]
    take = {}
    for i, (path, size) in entries.items():
        head, _, kind = path.rpartition(".")
        if head == stem:
            take[-1 if kind.upper() == "MLV" else int(kind[1:])] = (i, path, size)
    if sorted(take) != list(range(-1, len(take) - 1)):
        raise RuntimeError(f"{stem}: a piece of this take is missing on the card")
    if any(size == 0 for _, _, size in take.values()):
        raise RuntimeError(f"{stem}: the camera could not read the size of a piece")
    return [take[k] for k in sorted(take)]


def check_pieces(first, count):
    """Older camera modules list only the .MLV file."""
    with first.open("rb") as f:
        head = f.read(28)
    if len(head) == 28 and head[:4] == b"MLVI":
        want = struct.unpack_from("<H", head, 26)[0]
        if want > count:
            raise RuntimeError(f"{first.name}: got {count} of {want} pieces of this take. "
                               "Copy the .M00 and later files from the card")


def files_copy(path, size, out):
    """Read from the combined bridge with exclusive ownership of the file path."""
    import importlib
    import time
    control = importlib.import_module("5d4_control")
    storage = importlib.import_module("5d4_storage")

    def mode(target=None):
        with control.session() as request:
            state = control.run(request, action="mode" if target else "state", mode=target)
        if any(state[k] for k in ("recording", "recording_custom", "streaming", "mounted")):
            raise RuntimeError("camera busy")
        return state["mode"]

    original = mode()
    if original not in ("ptp", "files"):
        raise RuntimeError("camera is not in PTP or Files mode")
    try:
        if original == "ptp":
            if mode("files") != "files":
                raise RuntimeError("Files mode unavailable")
            time.sleep(0.25)
        ptp = storage.PTP()
        try:
            fs = storage.ModuleBackend(ptp, writable=False, lease=True)
        except BaseException:
            ptp.close()
            raise
        try:
            return copy_stream(fs, path, size, out)
        finally:
            fs.close()
    finally:
        if original == "ptp" and mode("ptp") != "ptp":
            raise RuntimeError("failed to restore PTP mode")


def copy_stream(fs, path, size, out):
    """Copy a finalized clip. Recheck both ends of a partial file on resume."""
    import hashlib
    import os
    import time

    if not path.startswith(("A:/", "B:/")):
        raise ValueError("invalid card path")
    parts = path.replace(":", "", 1).split("/")
    node = fs.stat(parts)
    if not node or node.isdir or node.size != size or not size:
        raise RuntimeError("missing or resized clip")
    out.mkdir(parents=True, exist_ok=True)
    dest = out / "_".join(parts)
    partial = dest.with_name(dest.name + ".part")
    if already_here(dest, size, fs.step, lambda pos, n: fs.read(parts, pos, n)):
        return dest
    digest = hashlib.sha256()
    start = time.monotonic()
    try:
        fd = os.open(partial, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    except OSError as exc:
        raise RuntimeError(f"cannot open {partial}") from exc
    with os.fdopen(fd, "r+b") as f:
        import fcntl
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        st = os.fstat(fd)
        if st.st_nlink != 1 or st.st_size > size or dest.exists():
            raise RuntimeError("unexpected partial file")
        offset = st.st_size // fs.step * fs.step
        if offset:
            for pos in sorted({0, offset - fs.step}):
                f.seek(pos)
                if fs.read(parts, pos, fs.step) != f.read(fs.step):
                    raise RuntimeError("partial file does not match camera")
            f.seek(0)
            for _ in range(offset // fs.step):
                digest.update(f.read(fs.step))
        for data in fs.stream_file(parts, size, offset):
            f.write(data)
            digest.update(data)
        if f.tell() != size:
            raise RuntimeError("incomplete file")
        f.flush()
        os.fsync(fd)
        publish(partial, dest)
    elapsed = time.monotonic() - start
    print(f"Files: {size-offset} bytes in {elapsed:.2f}s, {(size-offset)/elapsed/1e6:.2f} MB/s, "
          f"local SHA256 {digest.hexdigest()}", file=sys.stderr)
    return dest


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--pattern", default="*")
    ap.add_argument("--get")
    ap.add_argument("--out", type=Path, default=Path("."))
    ap.add_argument("--mlv-list", action="store_true")
    ap.add_argument("--mlv-get", type=int, metavar="INDEX")
    ap.add_argument("--geometry", action="store_true", help="report Bayer DMA sizes in the current mode")
    ap.add_argument("--rec-logs", type=Path, metavar="DIR", help="download RAW4K.LOG/CSV and FHDPOLL.CSV")
    ap.add_argument("--ch8-frame", type=Path, metavar="FILE",
                    help="save one EDMAC 8 Bayer buffer (1080p Live View) for format analysis")
    ap.add_argument("--live-view", action="store_true",
                    help="with --geometry: start Canon remote Live View for the check, then stop it")
    ap.add_argument("--legacy-crc", action="store_true", help="force camera-side CRC for MLV")
    a = ap.parse_args()
    ptp = PTP()
    try:
        if a.rec_logs:
            rec_logs(ptp, a.rec_logs)
            return
        if a.ch8_frame:
            ch8_frame(ptp, a.ch8_frame)
            return
        if a.geometry:
            if not a.live_view:
                geometry(ptp)
                return
            import time
            ptp.call(0x9114, 1)             # SetRemoteMode
            try:
                code, _ = ptp.call(0x9151)  # InitiateViewfinder
                if code != 0x2001:
                    raise RuntimeError(f"InitiateViewfinder: {code:#06x}")
                try:
                    time.sleep(2)
                    geometry(ptp)
                    time.sleep(1)
                    geometry(ptp)
                finally:
                    ptp.call(0x9152)        # TerminateViewfinder
            finally:
                ptp.call(0x9114, 0)
            return
        if a.mlv_list or a.mlv_get is not None:
            rawusb_check(ptp)
            combined = ptp.last_params[1] & 0x800
            if a.mlv_list:
                for i, size, path in mlv_list(ptp):
                    print(f"{i:3d} {size if size is not None else '?':>12} {path}")
            if a.mlv_get is not None:
                pieces = take_pieces({i: (path, size) for i, size, path in mlv_list(ptp)}, a.mlv_get)
                files = []
                if combined and not a.legacy_crc:
                    owner, ptp = ptp, None
                    owner.close()
                    for _, path, size in pieces:
                        files.append(files_copy(path, size, a.out))
                        print(files[-1])
                else:
                    for i, _, _ in pieces:
                        files.append(mlv_get(ptp, i, a.out))
                        print(files[-1])
                check_pieces(files[0], len(files))
            return
        objs = [o for o in objects(ptp) if o["format"] != 0x3001]
        if a.list:
            for o in objs:
                if fnmatch.fnmatch(o["name"].upper(), a.pattern.upper()):
                    print(f"{o['storage']:08x} {o['handle']:08x} {o['size']:>12} {o['mtime']} {o['name']}")
        if a.get:
            match = [o for o in objs if o["name"].upper() == a.get.upper() or
                     f"{o['handle']:08x}" == a.get.lower().removeprefix("0x")]
            if not match:
                sys.exit(f"{a.get} not found")
            if len(match) > 1:
                sys.exit("\n".join([f"{a.get} is on the camera more than once. Use --get HANDLE:"] +
                    [f"{o['handle']:08x} card {o['storage']:08x} {o['size']} bytes {o['mtime']}" for o in match]))
            o = match[0]
            a.out.mkdir(parents=True, exist_ok=True)
            dest = a.out / o["name"]
            if dest.exists():
                raise FileExistsError(dest)
            partial, f = new_partial(dest)
            with f:
                code, _ = ptp.call(0x1009, o["handle"], sink=f.write)
            if code != 0x2001:
                sys.exit(f"GetObject: {code:#06x}. The incomplete file is {partial}")
            # PTP cannot give sizes of 4 GB and more.
            if o["size"] != 0xffffffff and partial.stat().st_size != o["size"]:
                sys.exit(f"Got {partial.stat().st_size} of {o['size']} bytes. The incomplete file is {partial}")
            publish(partial, dest)
            print(f"{dest} {dest.stat().st_size} bytes (camera says {o['size']})")
    finally:
        if ptp is not None:
            ptp.close()


if __name__ == "__main__":
    main()
