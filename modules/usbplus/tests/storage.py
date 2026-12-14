"""Offline host protocol regression. No USB or FUSE dependencies."""
from pathlib import Path
from types import ModuleType
import runpy
import sys
from unittest.mock import patch

fuse = ModuleType("fuse")
fuse.Operations, fuse.FUSE, fuse.FuseOSError = object, object, OSError
with patch.dict(sys.modules, {"usb": ModuleType("usb"), "usb.core": ModuleType("usb.core"),
                              "usb.util": ModuleType("usb.util"), "fuse": fuse}):
    host = runpy.run_path(str(Path(__file__).resolve().parents[3] / "tools/5d4_storage.py"))

data = bytes(range(251)) * 5000


class Camera:
    def __init__(self, step):
        self.step, self.calls = step, []

    def call(self, op, cmd, **opts):
        assert op == 0xa1ea
        self.calls.append(cmd)
        if cmd == 5:
            self.last_params = (1, self.step)
        elif cmd == 4:
            self.last_params = (len(data), 2)
        elif cmd == 1:
            assert opts["upload"] == b"A:/test"
        elif cmd != 6:
            assert cmd >> 28 == (4 if self.step == 1 << 20 else 3)
            offset = (cmd & 0xfffffff) * self.step
            return 0x2001, data[offset:offset + self.step]
        return 0x2001, b""

    def close(self):
        self.calls.append("close")


for lease, step in [(False, 65536), (True, 65536), (True, 1 << 20)]:
    cam = Camera(step)
    fs = host["ModuleBackend"](cam, writable=lease, lease=lease)
    assert not fs.writable
    for pos in (0, 7, step-20, len(data)-2, len(data)):
        assert fs.read(["A", "test"], pos, 50) == data[pos:pos+50]
    if lease:
        assert cam.calls.count((4 if step == 1 << 20 else 3) << 28) == 1
    fs.close()
    fs.close()
    assert cam.calls.count(6) == int(lease) and cam.calls.count("close") == 1
print("legacy, negotiated and fallback reads passed")

# The virtual device directory is scoped to this mount, never the host /dev.
import importlib
import json
import os
import stat
import struct
import tempfile
import zlib
sys.path.insert(0,str(Path(__file__).resolve().parents[3]/"tools"))
views=importlib.import_module("5d4_devices")
ctl=views.control
class ViewCamera:
    bad=False
    ticks=0
    def call(self,op,*args,**kw):
        if op==ctl.bridge.RAWUSB_OPCODE:
            assert args==(ctl.BASE,)
            self.ticks+=1
            row=[ctl.BASE,1,self.ticks,1]+[0]*(len(ctl.FIELDS)-4)
            raw=struct.pack("<%dI"%len(row),*row)
            self.last_params=(len(raw),zlib.crc32(raw)^int(self.bad))
            return 0x2001,raw
        assert op==0xa1ea
        if args==(1,):
            self.drive=kw["upload"]
        elif args==(4,):
            if self.drive==b"A:": return 0x2002,b""
            self.last_params=(0,2)
        else:
            raise AssertionError(args)
        return 0x2001,b""
    def close(self): pass

with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)/"RAM4.BIN"
    p.write_bytes(data)
    cam=ViewCamera()
    backend=host["ModuleBackend"](cam,True)
    dev=views.device_fs(host["CameraFS"],OSError)(backend,memory=p)
    assert stat.S_ISDIR(dev.getattr("/B")["st_mode"])
    assert dev.readdir("/",None)==[".","..","B","dev"]
    assert dev.readlink("/dev/sdb")=="../B"
    assert "sda" not in dev.readdir("/dev",None)
    assert dev.read("/dev/mem",31,70001,0)==data[70001:70032]
    h=dev.open("/dev/sensor",os.O_RDONLY)
    one=dev.read("/dev/sensor",9,0,h)
    dev.getattr("/dev/sensor")
    assert json.loads(one+dev.read("/dev/sensor",4096,9,h))["uptime_ms"]==1
    dev.release("/dev/sensor",h)
    cam.bad=True
    for path,flags in [("/dev/state",0),("/dev/mem",os.O_RDWR),("/dev/rom",0)]:
        try: dev.open(path,flags)
        except OSError: pass
        else: raise AssertionError(path)
    dev.destroy("/")
    assert dev.dumps["mem"].closed and p.read_bytes()==data
print("Device views, missing slot, root stat, frozen sensor sample, CRC and snapshot protection passed")
