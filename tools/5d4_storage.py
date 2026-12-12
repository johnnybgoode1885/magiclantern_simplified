#!/usr/bin/env python3
"""Mount the 5D Mark IV card volumes as a local filesystem.

The camera enumerates as a PTP still-image device (USB class 6). Firmware
1.3.3 has no USB mass-storage class and does not advertise MTP. Canon
rejects SendObject, so writes go through usbstor.mo (card files, both
volumes) after that module is loaded. Until then the mount is read-only
and only shows the DCIM/MISC objects Canon publishes.

  python3 5d4_storage.py
  python3 5d4_storage.py --unmount

Without modules/usbstor loaded, Canon only publishes DCIM and MISC, under
/SD and /CF. After usbstor.mo loads, the same mount shows the whole of A:
and B:, including ML/. Restart with the cable unplugged to load the module.

The PTP session keeps Canon's PC-connect screen up until the filesystem is
unmounted. Card writes require version 2 of usbstor.
"""
import argparse
import calendar
import errno
import os
import struct
import subprocess
import sys
import time
from pathlib import Path

import usb.core
import usb.util

try:
    from fuse import FUSE, FuseOSError, Operations
except ImportError:
    sys.exit("install fusepy in this interpreter (pip install fusepy)")

OPCODE = 0xA1EA
MAGIC = 0x55534653
CHUNK = 64 * 1024
DIR = 0o040555
REG = 0o100444


def ptp_string(buf, off):
    n = buf[off]
    text = buf[off + 1: off + 1 + 2 * n].decode("utf-16-le").rstrip("\0")
    return text, off + 1 + 2 * n


def ptp_time(text):
    digits = "".join(ch for ch in text if ch.isdigit())
    if len(digits) < 14:
        return 0
    try:
        return int(calendar.timegm(time.strptime(digits[:14], "%Y%m%d%H%M%S")))
    except ValueError:
        return 0


class PTP:
    def __init__(self):
        found = [(c, i) for c in usb.core.find(find_all=True, idVendor=0x04A9)
                 for i in c.get_active_configuration()
                 if (i.bInterfaceClass, i.bAlternateSetting) == (6, 0)]
        if len(found) != 1:
            raise RuntimeError("connect exactly one Canon camera")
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

    def call(self, opcode, *params, upload=None, download=False, tid=None):
        if tid is None:
            self.tid += 1
            tid = self.tid
        command = struct.pack("<IHHI" + "I" * len(params),
                              12 + 4 * len(params), 1, opcode, tid, *params)
        if self.out.write(command, timeout=2000) != len(command):
            raise RuntimeError("short PTP command write")
        if upload is not None:
            packet = struct.pack("<IHHI", 12 + len(upload), 2, opcode, tid) + upload
            if self.out.write(packet, timeout=5000) != len(packet):
                raise RuntimeError("short PTP data write")
        timeout = 30000 if download or upload is not None else 5000
        response = bytes(self.inp.read(1024 * 1024, timeout=timeout))
        data = b""
        if len(response) >= 12:
            length, kind, code, got = struct.unpack_from("<IHHI", response)
            if kind == 2:
                if code != opcode or got != tid or length < 12:
                    raise RuntimeError("invalid PTP data container")
                packet = bytearray(response)
                while len(packet) < length:
                    packet.extend(self.inp.read(min(1024 * 1024, length - len(packet)), timeout=timeout))
                data = bytes(packet[12:length])
                response = bytes(packet[length:]) or bytes(self.inp.read(512, timeout=timeout))
        if len(response) < 12:
            raise RuntimeError("short PTP response")
        length, kind, code, got = struct.unpack_from("<IHHI", response)
        if kind != 3 or got != tid or length != len(response) or (length - 12) % 4:
            raise RuntimeError("unexpected PTP response")
        self.last_params = struct.unpack_from(f"<{(length - 12) // 4}I", response, 12)
        if download and not data and code == 0x2001:
            raise RuntimeError("PTP response had no data")
        return code, data


class Node:
    def __init__(self, name, size, isdir, mtime, handle=None):
        self.name = name
        self.size = size
        self.isdir = isdir
        self.mtime = mtime
        self.handle = handle
        self.children = {}


class Backend:
    def stat(self, parts):
        raise NotImplementedError

    def read(self, parts, offset, size):
        raise NotImplementedError

    def close(self):
        pass


class PtpBackend(Backend):
    """Canon object list: /SD and /CF, DCIM and MISC only."""

    def __init__(self, ptp):
        self.ptp = ptp
        self.root = Node("", 0, True, 0)
        self.loaded = 0
        self.refresh()

    def refresh(self):
        code, data = self.ptp.call(0x1004)
        if code != 0x2001 or len(data) < 4:
            raise RuntimeError(f"GetStorageIDs: {code:#06x}")
        count = struct.unpack_from("<I", data)[0]
        storages = struct.unpack_from(f"<{count}I", data, 4)
        root = Node("", 0, True, 0)
        for sid in storages:
            code, info = self.ptp.call(0x1005, sid)
            if code != 0x2001:
                continue
            off = 6 + 8 + 8 + 4
            label, off = ptp_string(info, off)
            ptp_string(info, off)
            code, data = self.ptp.call(0x1007, sid, 0, 0)
            if code != 0x2001 or len(data) < 4:
                handles = ()
            else:
                count = struct.unpack_from("<I", data)[0]
                handles = struct.unpack_from(f"<{count}I", data, 4)
            by_handle = {}
            for handle in handles:
                code, raw = self.ptp.call(0x1008, handle)
                if code != 0x2001 or len(raw) < 53:
                    continue
                fmt, size, parent = struct.unpack_from("<HII", raw, 4)
                # ObjectFormat is at 4, but size is at 8 and parent at 38.
                size = struct.unpack_from("<I", raw, 8)[0]
                parent = struct.unpack_from("<I", raw, 38)[0]
                name, off = ptp_string(raw, 52)
                _, off = ptp_string(raw, off)
                modified, _ = ptp_string(raw, off)
                by_handle[handle] = Node(name, 0 if fmt == 0x3001 else size,
                                         fmt == 0x3001, ptp_time(modified), handle)
                by_handle[handle].parent = parent
            volume = Node(label or f"{sid:04x}", 0, True, 0)
            linked = set()
            for node in by_handle.values():
                parent = by_handle.get(node.parent)
                if parent is not None and parent.isdir:
                    self._add(parent, node)
                    linked.add(id(node))
            for node in by_handle.values():
                if id(node) not in linked:
                    self._add(volume, node)
            self._add(root, volume)
        self.root = root
        self.loaded = time.monotonic()

    @staticmethod
    def _add(parent, node):
        name = node.name
        if name in parent.children:
            name = f"{name}.{node.handle:08x}"
            node.name = name
        parent.children[name] = node

    def _node(self, parts, refresh=True):
        if refresh and time.monotonic() - self.loaded > 15:
            self.refresh()
        node = self.root
        for name in parts:
            node = node.children.get(name)
            if node is None:
                return None
        return node

    def stat(self, parts):
        node = self._node(parts)
        if node is None and parts:
            self.refresh()
            node = self._node(parts, refresh=False)
        return node

    def read(self, parts, offset, size):
        node = self.stat(parts)
        if node is None or node.isdir or node.handle is None:
            raise FuseOSError(errno.EISDIR if node and node.isdir else errno.ENOENT)
        if offset >= node.size or size <= 0:
            return b""
        size = min(size, node.size - offset)
        code, data = self.ptp.call(0x101B, node.handle, offset, size, download=True)
        if code != 0x2001:
            raise FuseOSError(errno.EIO)
        return data

    def close(self):
        self.ptp.close()


class ModuleBackend(Backend):
    """Whole-card listing from usbstor.mo. Paths are /A and /B."""

    def __init__(self, ptp, writable=False):
        self.ptp = ptp
        self.writable = writable
        self.cache = {}

    def _card_path(self, parts):
        if not parts:
            return None
        if parts[0] not in ("A", "B"):
            return None
        return parts[0] + ":" + ("/" + "/".join(parts[1:]) if len(parts) > 1 else "")

    def _set_path(self, card):
        code, _ = self.ptp.call(OPCODE, 1, upload=card.encode("ascii"))
        if code != 0x2001:
            raise FuseOSError(errno.ENOENT)

    def stat(self, parts):
        if not parts:
            return Node("", 0, True, 0)
        key = tuple(parts)
        cached = self.cache.get(key)
        if cached and cached[0] > time.monotonic():
            return cached[1]
        card = self._card_path(parts)
        if card is None:
            return None
        try:
            self._set_path(card)
            code, _ = self.ptp.call(OPCODE, 4)
        except FuseOSError:
            return None
        except RuntimeError as error:
            raise FuseOSError(errno.EIO) from error
        if code != 0x2001 or len(self.ptp.last_params) < 2:
            return None
        size, flags = self.ptp.last_params[0], self.ptp.last_params[1]
        node = Node(parts[-1], 0 if flags == 1 else size, flags == 1, 0)
        self.cache[key] = (time.monotonic() + 8, node)
        return node

    def readdir(self, parts):
        if not parts:
            names = []
            for letter in ("A", "B"):
                if self.stat([letter]) is not None:
                    names.append(letter)
            return names
        card = self._card_path(parts)
        if card is None:
            raise FuseOSError(errno.ENOENT)
        self._set_path(card)
        code, data = self.ptp.call(OPCODE, 2, download=True)
        if code != 0x2001 or len(data) < 4:
            raise FuseOSError(errno.EIO)
        count = struct.unpack_from("<I", data)[0]
        off = 4
        names = []
        parent = tuple(parts)
        for _ in range(count):
            if off + 12 > len(data):
                raise FuseOSError(errno.EIO)
            kind, nlen, _zero, size, _stamp = struct.unpack_from("<BBHII", data, off)
            name = data[off + 12: off + 12 + nlen].decode("latin1")
            off += 12 + nlen
            if not name or "/" in name:
                continue
            names.append(name)
            node = Node(name, 0 if kind == 1 else size, kind == 1, 0)
            self.cache[parent + (name,)] = (time.monotonic() + 8, node)
        return names

    def read(self, parts, offset, size):
        node = self.stat(parts)
        if node is None:
            raise FuseOSError(errno.ENOENT)
        if node.isdir:
            raise FuseOSError(errno.EISDIR)
        if offset >= node.size or size <= 0:
            return b""
        size = min(size, node.size - offset)
        card = self._card_path(parts)
        out = bytearray()
        while len(out) < size:
            pos = offset + len(out)
            index = pos // CHUNK
            skip = pos % CHUNK
            self._set_path(card)
            code, data = self.ptp.call(OPCODE, 0x30000000 | index, download=True)
            if code != 0x2001:
                raise FuseOSError(errno.EIO)
            piece = data[skip: skip + (size - len(out))]
            if not piece:
                break
            out += piece
        return bytes(out)

    def _mutate(self, command, upload=None):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        code, _ = self.ptp.call(OPCODE, command, upload=upload)
        self.cache.clear()
        if code != 0x2001:
            raise FuseOSError(errno.EIO)

    def create(self, parts):
        self._set_path(self._card_path(parts))
        self._mutate(0x12)

    def write(self, parts, data, offset):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        card = self._card_path(parts)
        view = memoryview(data)
        pos = 0
        while pos < len(view):
            chunk = view[pos:pos + CHUNK]
            self._set_path(card)
            self._mutate(0x11, upload=struct.pack("<I", offset + pos) + chunk)
            pos += len(chunk)
        return len(data)

    def unlink(self, parts):
        self._set_path(self._card_path(parts))
        self._mutate(0x13)

    def mkdir(self, parts):
        self._set_path(self._card_path(parts))
        self._mutate(0x14)

    def rmdir(self, parts):
        self._set_path(self._card_path(parts))
        self._mutate(0x15)

    def rename(self, old, new):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        src = self._card_path(old).encode("ascii")
        dst = self._card_path(new).encode("ascii")
        if not src or not dst or len(src) > 118 or len(dst) > 118:
            raise FuseOSError(errno.ENAMETOOLONG)
        self._mutate(0x16, upload=bytes([len(src)]) + src + bytes([len(dst)]) + dst)

    def truncate(self, parts, length):
        self._set_path(self._card_path(parts))
        self._mutate(0x17, upload=struct.pack("<I", length))

    def close(self):
        self.ptp.close()


def module_version(ptp):
    code, _ = ptp.call(OPCODE, 0)
    if code == 0x2001 and ptp.last_params[:1] == (MAGIC,):
        return ptp.last_params[1] if len(ptp.last_params) > 1 else 1
    return 0


class CameraFS(Operations):
    def __init__(self, backend):
        self.backend = backend
        self.writable = bool(getattr(backend, "writable", False))
        self.uid = os.getuid()
        self.gid = os.getgid()

    def _parts(self, path):
        path = path.strip("/")
        return [] if not path else path.split("/")

    def _stat_node(self, path):
        parts = self._parts(path)
        if isinstance(self.backend, ModuleBackend):
            if parts:
                node = self.backend.stat(parts)
            else:
                node = Node("", 0, True, 0)
            if node is None:
                raise FuseOSError(errno.ENOENT)
            return node
        node = self.backend.stat(parts)
        if node is None:
            raise FuseOSError(errno.ENOENT)
        return node

    def getattr(self, path, fh=None):
        node = self._stat_node(path)
        now = int(time.time())
        mode = (0o040755 if node.isdir else 0o100644) if self.writable else (DIR if node.isdir else REG)
        return dict(st_mode=mode, st_nlink=2 if node.isdir else 1,
                    st_size=0 if node.isdir else node.size, st_uid=self.uid, st_gid=self.gid,
                    st_atime=node.mtime or now, st_mtime=node.mtime or now, st_ctime=node.mtime or now)

    def readdir(self, path, fh):
        parts = self._parts(path)
        if isinstance(self.backend, ModuleBackend):
            names = self.backend.readdir(parts)
        else:
            node = self.backend.stat(parts)
            if node is None or not node.isdir:
                raise FuseOSError(errno.ENOTDIR if node else errno.ENOENT)
            names = list(node.children)
        return [".", "..", *names]

    def open(self, path, flags):
        if not self.writable and flags & (os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_TRUNC):
            raise FuseOSError(errno.EROFS)
        node = self._stat_node(path)
        if node.isdir:
            raise FuseOSError(errno.EISDIR)
        return 0

    def read(self, path, size, offset, fh):
        return self.backend.read(self._parts(path), offset, size)

    def _write_backend(self):
        if not isinstance(self.backend, ModuleBackend):
            raise FuseOSError(errno.EROFS)
        return self.backend

    def create(self, path, mode, fi=None):
        self._write_backend().create(self._parts(path))
        return 0

    def write(self, path, data, offset, fh):
        return self._write_backend().write(self._parts(path), data, offset)

    def truncate(self, path, length, fh=None):
        self._write_backend().truncate(self._parts(path), length)
        return 0

    def unlink(self, path):
        self._write_backend().unlink(self._parts(path))

    def mkdir(self, path, mode):
        self._write_backend().mkdir(self._parts(path))

    def rmdir(self, path):
        self._write_backend().rmdir(self._parts(path))

    def rename(self, old, new):
        self._write_backend().rename(self._parts(old), self._parts(new))

    def chmod(self, path, mode):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        return 0

    def chown(self, path, uid, gid):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        return 0

    def destroy(self, path):
        self.backend.close()


def main():
    default = Path("mnt/camera")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--mount", type=Path, default=default)
    parser.add_argument("--unmount", action="store_true")
    args = parser.parse_args()
    if args.unmount:
        subprocess.check_call(["fusermount", "-u", str(args.mount)])
        return
    args.mount.mkdir(parents=True, exist_ok=True)
    ptp = PTP()
    try:
        version = module_version(ptp)
        if version:
            backend = ModuleBackend(ptp, writable=version >= 2)
            mode = "full card, writable" if version >= 2 else "full card, read-only module"
        else:
            backend = PtpBackend(ptp)
            mode = "read-only DCIM/MISC (restart with the cable out to load usbstor.mo)"
    except Exception:
        ptp.close()
        raise
    print(f"mounted {args.mount} ({mode})", flush=True)
    FUSE(CameraFS(backend), str(args.mount), foreground=True, nothreads=True,
         ro=not getattr(backend, "writable", False),
         fsname="5d4", attr_timeout=2, entry_timeout=2)


if __name__ == "__main__":
    try:
        main()
    except FuseOSError:
        raise
    except Exception as error:
        sys.exit(str(error))
