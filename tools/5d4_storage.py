#!/usr/bin/env python3
"""Mount the 5D Mark IV card volumes as a local filesystem.

The camera enumerates as a PTP still-image device (USB class 6). Firmware
1.3.3 has no USB mass-storage class and does not advertise MTP. Canon
rejects SendObject, so writes go through usbstor.mo (card files, both
volumes) after that module is loaded. Until then the mount is read-only
and only shows the DCIM/MISC objects Canon publishes.

  python3 5d4_storage.py
  python3 5d4_storage.py --unmount

With the combined rawusb build select Files before mounting. Writes
require enabling USB card writes first. Unmount before switching.

Without either file service, Canon only publishes DCIM and MISC, under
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
        try:
            code, _ = self.call(0x1002, 1, tid=0)
            if code != 0x2001:
                raise RuntimeError(f"OpenSession: {code:#06x} (check session ownership)")
        except Exception:
            self.abandon()
            raise

    def close(self):
        try:
            self.call(0x1003)
        finally:
            self.abandon()

    def abandon(self):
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
        # Rename verifies the complete copy before erasing the source.
        timeout = 30000 if download or upload is not None else 5000
        if opcode == OPCODE and params == (0x16,):
            timeout = 600000
        response = bytes(self.inp.read(1024 * 1024, timeout=timeout))
        data = b""
        if len(response) >= 12:
            length, kind, code, got = struct.unpack_from("<IHHI", response)
            if kind == 2:
                if opcode == OPCODE and length > (1 << 20) + 12:
                    raise RuntimeError("invalid file data length")
                if code != opcode or got != tid or length < 12:
                    raise RuntimeError("invalid PTP data container")
                packet = bytearray(response)
                while len(packet) < length:
                    part = self.inp.read(min(1024 * 1024, length - len(packet)), timeout=timeout)
                    if not part:
                        raise RuntimeError("incomplete PTP data")
                    packet.extend(part)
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


NO_SIZE = 0xffffffffffff  # the camera could not read the size


class ModuleBackend(Backend):
    """Whole-card listing from usbstor.mo. Paths are /A and /B."""

    def __init__(self, ptp, writable=False, lease=False):
        self.ptp = ptp
        self.writable = writable
        self.cache = {}
        self.lease = lease
        self.step = CHUNK
        self.window = None
        self.closed = False
        self.failed = False
        if lease:
            code, _ = ptp.call(OPCODE, 5)
            if code != 0x2001:
                raise RuntimeError("USB Files mode unavailable")
            if ptp.last_params not in ((1, CHUNK), (2, CHUNK), (1, 1 << 20), (2, 1 << 20)):
                ptp.call(OPCODE, 6)
                raise RuntimeError("invalid USB file window")
            version, self.step = ptp.last_params
            self.writable = writable and version == 2

    def _call(self, *args, **kwargs):
        if self.closed or self.failed:
            raise FuseOSError(errno.ENODEV)
        try:
            return self.ptp.call(*args, **kwargs)
        except (OSError, RuntimeError) as error:
            # No further commands on an interrupted or desynchronized session.
            self.failed = True
            self.cache.clear()
            self.window = None
            raise FuseOSError(errno.EIO) from error

    def _card_path(self, parts):
        if self.closed or self.failed:
            raise FuseOSError(errno.ENODEV)
        if not parts:
            return None
        if parts[0] not in ("A", "B"):
            return None
        for name in parts[1:]:
            if (not name or name.endswith((" ", ".")) or
                    any(ord(c) < 32 or ord(c) > 126 or c in '/\\:*?"<>|' for c in name)):
                raise FuseOSError(errno.EINVAL)
        card = parts[0] + ":" + ("/" + "/".join(parts[1:]) if len(parts) > 1 else "")
        if len(card) > 119:
            raise FuseOSError(errno.ENAMETOOLONG)
        return card

    def _target(self, parts):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        card = self._card_path(parts)
        if not card or len(parts) < 2:
            raise FuseOSError(errno.EPERM)
        return card

    def _set_path(self, card):
        code, _ = self._call(OPCODE, 1, upload=card.encode("ascii"))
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
            code, _ = self._call(OPCODE, 4)
        except FuseOSError:
            if self.failed:
                raise
            return None
        if code != 0x2001 or len(self.ptp.last_params) < 2:
            return None
        size, flags = self.ptp.last_params[0], self.ptp.last_params[1]
        # Builds from before December 2026 send no upper half.
        if len(self.ptp.last_params) > 2:
            size |= self.ptp.last_params[2] << 32
        # Some 5D4 builds report a successful size lookup for B:/.
        # A successfully resolved drive root is always a directory.
        directory = len(parts) == 1 or flags == 1
        node = Node(parts[-1], 0 if directory else size, directory, 0)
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
        names = []
        parent = tuple(parts)
        seen = set()
        skip = 0
        while True:
            self._set_path(card)
            cmd = 2 if not skip else 0x20000000 | skip
            code, data = self._call(OPCODE, cmd, download=True)
            if code != 0x2001 or len(data) < 4:
                raise FuseOSError(errno.EIO)
            count = struct.unpack_from("<I", data)[0]
            response = self.ptp.last_params
            if count > 256 or len(response) < 2 or count != response[0]:
                raise FuseOSError(errno.EIO)
            off = 4
            for _ in range(count):
                if off + 12 > len(data):
                    raise FuseOSError(errno.EIO)
                kind, nlen, high, size, _stamp = struct.unpack_from("<BBHII", data, off)
                if kind not in (1, 2) or not nlen or off + 12 + nlen > len(data):
                    raise FuseOSError(errno.EIO)
                raw = data[off + 12:off + 12 + nlen]
                off += 12 + nlen
                if not raw.isascii():
                    continue
                name = raw.decode("ascii")
                try:
                    self._card_path([*parts, name])
                except FuseOSError:
                    continue  # cannot address this name through the camera API
                if name in seen:
                    raise FuseOSError(errno.EIO)
                seen.add(name)
                names.append(name)
                size |= high << 32
                if kind == 2 and size == NO_SIZE:
                    # Not cached: stat asks again and fails if the camera still can't tell.
                    self.cache.pop(parent + (name,), None)
                    continue
                node = Node(name, 0 if kind == 1 else size, kind == 1, 0)
                self.cache[parent + (name,)] = (time.monotonic() + 8, node)
            if off != len(data):
                raise FuseOSError(errno.EIO)
            if not response[1]:
                break
            if not count or skip + count > 0x0fffffff:
                raise FuseOSError(errno.EOVERFLOW)
            skip += count
        return names

    def stream_file(self, parts, size, offset=0, stop=None):
        """Exclusive Files session. Do not interleave other path operations."""
        if not self.lease or self.writable:
            raise RuntimeError("streaming requires a read-only lease")
        if stop is None:
            stop = size
        if not 0 <= offset <= stop <= size or offset % self.step:
            raise ValueError("invalid file range")
        self._set_path(self._card_path(parts))
        base = 0x30000000 if self.step == CHUNK else 0x40000000
        if self.step == 1 << 20:
            # Original combined builds reject this query and use indexed reads.
            code, _ = self._call(OPCODE, 8)
            if code == 0x2001 and self.ptp.last_params == (0x60000000,):
                base = 0x60000000
            elif code != 0x2002:
                raise RuntimeError("unexpected sequential read capability")
        for pos in range(offset, stop, self.step):
            code, data = self._call(OPCODE, base | (pos // self.step), download=True)
            count = min(self.step, size - pos)
            if (code != 0x2001 or len(data) != count or
                    self.ptp.last_params[:2] != (count, size & 0xffffffff) or
                    (len(self.ptp.last_params) > 2 and self.ptp.last_params[2] != size >> 32)):
                raise RuntimeError(f"file changed or incomplete read at {pos}")
            yield data[:stop - pos]

    def read(self, parts, offset, size):
        node = self.stat(parts)
        if node is None:
            raise FuseOSError(errno.ENOENT)
        if node.isdir:
            raise FuseOSError(errno.EISDIR)
        if offset < 0:
            raise FuseOSError(errno.EINVAL)
        if offset >= node.size or size <= 0:
            return b""
        size = min(size, node.size - offset)
        card = self._card_path(parts)
        out = bytearray()
        while len(out) < size:
            pos = offset + len(out)
            index, skip = divmod(pos, self.step)
            key = (card, index)
            if self.window and self.window[0] == key:
                data = self.window[1]
            else:
                self._set_path(card)
                base = 0x30000000 if self.step == CHUNK else 0x40000000
                code, data = self._call(OPCODE, base | index, download=True)
                if code != 0x2001 or len(data) != min(self.step, node.size - index * self.step):
                    raise FuseOSError(errno.EIO)
                if self.lease and not self.writable:
                    self.window = (key, data)
            piece = data[skip: skip + (size - len(out))]
            if not piece:
                raise FuseOSError(errno.EIO)
            out += piece
        return bytes(out)

    def _mutate(self, command, upload=None):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        code, _ = self._call(OPCODE, command, upload=upload)
        self.cache.clear()
        if code != 0x2001:
            raise FuseOSError(errno.EIO)

    def create(self, parts):
        card = self._target(parts)
        if self.stat(parts) is not None:
            raise FuseOSError(errno.EEXIST)
        self._set_path(card)
        self._mutate(0x12)

    def write(self, parts, data, offset):
        card = self._target(parts)
        if offset < 0 or offset + len(data) > 0xffffffff:
            raise FuseOSError(errno.EFBIG)
        view = memoryview(data)
        pos = 0
        while pos < len(view):
            chunk = view[pos:pos + CHUNK]
            self._set_path(card)
            self._mutate(0x11, upload=struct.pack("<I", offset + pos) + chunk)
            pos += len(chunk)
        return len(data)

    def unlink(self, parts):
        self._set_path(self._target(parts))
        self._mutate(0x13)

    def mkdir(self, parts):
        self._set_path(self._target(parts))
        self._mutate(0x14)

    def rmdir(self, parts):
        self._set_path(self._target(parts))
        self._mutate(0x15)

    def rename(self, old, new):
        if not self.writable:
            raise FuseOSError(errno.EROFS)
        src = self._target(old).encode("ascii")
        dst = self._target(new).encode("ascii")
        if src[:2] != dst[:2]:
            raise FuseOSError(errno.EXDEV)
        if src == dst:
            return
        if self.stat(new) is not None:
            raise FuseOSError(errno.EEXIST)
        self._mutate(0x16, upload=bytes([len(src)]) + src + bytes([len(dst)]) + dst)

    def truncate(self, parts, length):
        if not 0 <= length <= 0xffffffff:
            raise FuseOSError(errno.EFBIG)
        self._set_path(self._target(parts))
        self._mutate(0x17, upload=struct.pack("<I", length))

    def close(self):
        if self.closed:
            return
        self.closed = True
        try:
            if self.lease and not self.failed:
                try:
                    code, _ = self.ptp.call(OPCODE, 6)
                except (OSError, RuntimeError):
                    self.failed = True
                    raise
                if code != 0x2001:
                    raise RuntimeError("USB file release failed")
        finally:
            if self.failed:
                self.ptp.abandon()
            else:
                self.ptp.close()


def module_version(ptp):
    code, _ = ptp.call(OPCODE, 0)
    if code == 0x2001 and ptp.last_params[:1] == (MAGIC,):
        return ptp.last_params[1] if len(ptp.last_params) > 1 else 1
    return 0


class CameraFS(Operations):
    def __init__(self, backend, open_path=None):
        self.open_path = open_path
        self.backend = backend
        self.writable = bool(getattr(backend, "writable", False))
        self.uid = os.getuid()
        self.gid = os.getgid()
        self.mounted = int(time.time())
        self.changed = {}

    def init(self, path):
        # libfuse calls init only after the kernel accepted this mount.
        # A blocking opener here would deadlock on the first directory read.
        if self.open_path is not None:
            try:
                subprocess.Popen(["xdg-open", str(self.open_path)], close_fds=True)
            except OSError as exc:
                print(f"Mounted at {self.open_path}. Could not open file manager ({exc})", file=sys.stderr)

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
        # The camera sends no file times. A fixed one lets copy programs see that a file is unchanged.
        now = self.changed.get(path, self.mounted)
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
        if not self.writable or not isinstance(self.backend, ModuleBackend):
            raise FuseOSError(errno.EROFS)
        return self.backend

    def create(self, path, mode, fi=None):
        self._write_backend().create(self._parts(path))
        self.changed[path] = int(time.time())
        return 0

    def write(self, path, data, offset, fh):
        done = self._write_backend().write(self._parts(path), data, offset)
        self.changed[path] = int(time.time())
        return done

    def truncate(self, path, length, fh=None):
        self._write_backend().truncate(self._parts(path), length)
        self.changed[path] = int(time.time())
        return 0

    def unlink(self, path):
        self._write_backend().unlink(self._parts(path))

    def mkdir(self, path, mode):
        self._write_backend().mkdir(self._parts(path))

    def rmdir(self, path):
        self._write_backend().rmdir(self._parts(path))

    def rename(self, old, new):
        self._write_backend().rename(self._parts(old), self._parts(new))
        if old in self.changed:
            self.changed[new] = self.changed.pop(old)

    def fsync(self, path, datasync, fh):
        # The camera closes its O_SYNC file on every write. There is no
        # separate hardware cache barrier in this vendor operation.
        if isinstance(self.backend, ModuleBackend) and self.backend.failed:
            raise FuseOSError(errno.EIO)
        return 0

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
    parser.add_argument("--open", action="store_true", help="open the card read-only in the Linux file manager after mounting")
    parser.add_argument("--browse", action="store_true", help="open the mounted roots using the camera's current write permission")
    parser.add_argument("--devices", action="store_true", help="include /dev under this mount (combined module)")
    parser.add_argument("--memory-dump", type=Path, help="local RAM snapshot for /dev/mem")
    parser.add_argument("--rom-dump", type=Path, help="local ROM snapshot for /dev/rom")
    args = parser.parse_args()
    if (args.memory_dump or args.rom_dump) and not args.devices:
        parser.error("dump views require --devices")
    if sum((args.open, args.browse, args.unmount)) > 1:
        parser.error("choose only one of --open, --browse, --unmount")
    if args.unmount:
        subprocess.check_call(["fusermount", "-u", str(args.mount)])
        return
    args.mount.mkdir(parents=True, exist_ok=True)
    if args.browse and (os.path.ismount(args.mount) or any(args.mount.iterdir())):
        parser.error("mount directory must be empty and unmounted")
    ptp = PTP()
    try:
        version = module_version(ptp)
        if (args.devices or args.browse) and (not version or ptp.last_params[2:3] != (1,)):
            raise RuntimeError("Select Files on the camera and confirm with SET first")
        if version:
            backend = ModuleBackend(ptp, writable=version >= 2 and not args.open, lease=ptp.last_params[2:3] == (1,))
            mode = "full card, writable" if backend.writable else "full card, read-only module"
        else:
            if args.open:
                raise RuntimeError("Choose Files on the camera and confirm with SET first")
            backend = PtpBackend(ptp)
            mode = "read-only DCIM/MISC (select Files or load usbstor.mo for full access)"
    except Exception:
        ptp.close()
        raise
    print(f"requesting mount at {args.mount} ({mode})", flush=True)
    try:
        opener = args.mount.resolve() if args.open or args.browse else None
        if args.devices:
            from importlib import import_module
            views = import_module("5d4_devices").device_fs(CameraFS, FuseOSError)
            fs = views(backend, opener, args.memory_dump, args.rom_dump)
        else:
            fs = CameraFS(backend, opener)
        FUSE(fs, str(args.mount), foreground=True, nothreads=True, direct_io=args.devices,
             ro=not getattr(backend, "writable", False),
             fsname="5d4", attr_timeout=0 if args.devices else 2, entry_timeout=2)
    finally:
        if isinstance(backend, ModuleBackend):
            backend.close()


if __name__ == "__main__":
    try:
        main()
    except FuseOSError:
        raise
    except Exception as error:
        sys.exit(str(error))
