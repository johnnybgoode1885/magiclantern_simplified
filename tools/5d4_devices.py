"""Opt-in POSIX views inside the camera mount. Never modify host /dev."""
import errno
import importlib
import json
import os
from pathlib import Path
import stat
import struct
import time
import zlib

control = importlib.import_module("5d4_control")


def device_fs(base, error):
    class Devices(base):
        def __init__(self, backend, open_path=None, memory=None, rom=None):
            super().__init__(backend, open_path)
            self.handles = {}
            self.sequence = 0
            self.dumps = {}
            try:
                for name, path in (("mem", memory), ("rom", rom)):
                    if path is None:
                        continue
                    f = Path(path).open("rb")
                    self.dumps[name] = f
                    if not stat.S_ISREG(os.fstat(f.fileno()).st_mode):
                        raise ValueError("Expected a regular camera dump")
            except Exception:
                for f in self.dumps.values():
                    f.close()
                raise

        def _aliases(self):
            return {"sd" + drive.lower(): "../" + drive for drive in self.backend.readdir([])}

        def _sample(self, name):
            code, data = self.backend._call(control.bridge.RAWUSB_OPCODE, control.BASE, download=True)
            if code != 0x2001 or self.backend.ptp.last_params != (len(data), zlib.crc32(data)):
                raise error(errno.EIO)
            try:
                state = control.decode_state(data)
            except ValueError:
                raise error(errno.EIO)
            if name == "sensor":
                keys = ("uptime_ms", "live_view", "recording", "iso", "shutter", "aperture",
                        "efic_temp_raw", "raw_width", "raw_height", "raw_pitch", "raw_bits",
                        "black_level", "white_level")
                state = {k: state[k] for k in keys}
            return (json.dumps(state, sort_keys=True) + "\n").encode()

        def readdir(self, path, fh):
            if path == "/dev":
                return [".", "..", "sensor", "state", *self._aliases(), *self.dumps]
            names = super().readdir(path, fh)
            return names + ["dev"] if path == "/" else names

        def readlink(self, path):
            if path.startswith("/dev/") and path[5:] in (links := self._aliases()):
                return links[path[5:]]
            raise error(errno.EINVAL)

        def getattr(self, path, fh=None):
            if path != "/dev" and not path.startswith("/dev/"):
                return super().getattr(path, fh)
            name = path[5:]
            mode, size = stat.S_IFREG | 0o400, 0
            if path == "/dev":
                mode = stat.S_IFDIR | 0o500
            elif name in self.dumps:
                size = os.fstat(self.dumps[name].fileno()).st_size
            elif name in ("state", "sensor"):
                size = len(self.handles[fh]) if fh in self.handles else len(self._sample(name))
            elif name in (links := self._aliases()):
                mode, size = stat.S_IFLNK | 0o777, len(links[name])
            else:
                raise error(errno.ENOENT)
            now = time.time()
            return dict(st_mode=mode, st_nlink=1, st_uid=self.uid, st_gid=self.gid,
                        st_size=size, st_atime=now, st_ctime=now, st_mtime=now)

        def open(self, path, flags):
            if not path.startswith("/dev/"):
                return super().open(path, flags)
            if flags & (os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_TRUNC):
                raise error(errno.EROFS)
            name = path[5:]
            if name in self.dumps:
                return 0
            if name not in ("sensor", "state"):
                raise error(errno.ENOENT)
            self.sequence += 1
            self.handles[self.sequence] = self._sample(name)
            return self.sequence

        def read(self, path, size, offset, fh):
            if not path.startswith("/dev/"):
                return super().read(path, size, offset, fh)
            if min(size, offset) < 0:
                raise error(errno.EINVAL)
            name = path[5:]
            if name in self.dumps:
                return os.pread(self.dumps[name].fileno(), size, offset)
            if fh not in self.handles:
                raise error(errno.EBADF)
            return self.handles[fh][offset:offset+size]

        def release(self, path, fh):
            self.handles.pop(fh, None)
            return 0

        def destroy(self, path):
            for f in self.dumps.values():
                f.close()
            self.handles.clear()
            super().destroy(path)

    return Devices
