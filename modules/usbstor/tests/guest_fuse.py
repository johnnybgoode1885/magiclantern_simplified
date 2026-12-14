"""Inside the isolated guest only. Real fusepy, host client and C card handler."""
import ctypes as c
import os
import runpy
import sys
from types import ModuleType
from mock_ptp import Camera, Transfer

assert os.path.isfile("/guest-only-5d4") and os.getuid() == 1000
for name in ("usb", "usb.core", "usb.util"):
    sys.modules[name] = ModuleType(name)
client = runpy.run_path("/storage.py")
media = c.CDLL("/mock.so")
media.execute.argtypes = [c.c_uint, c.c_char_p, c.c_int, c.POINTER(Transfer)]
media.execute.restype = media.options.restype = None
media.options(1, 0, 0)
import importlib
import struct
import zlib
devices=importlib.import_module("5d4_devices")
ctl=devices.control
class DeviceCamera(Camera):
    def call(self, op, cmd, **kw):
        if op!=ctl.bridge.RAWUSB_OPCODE:
            return super().call(op,cmd,**kw)
        assert cmd==ctl.BASE
        values=[ctl.BASE,1,1234,1]+[0]*(len(ctl.FIELDS)-4)
        frame=struct.pack("<%dI"%len(values),*values)
        self.last_params=(len(frame),zlib.crc32(frame))
        return 0x2001,frame
cam = DeviceCamera(media)
assert client["module_version"](cam) == 2
backend = client["ModuleBackend"](cam, True, True)
view=devices.device_fs(client["CameraFS"],client["FuseOSError"])
client["FUSE"](view(backend,memory="/mock-ram"), "/camera", foreground=True, nothreads=True,
               ro=False, fsname="5d4", attr_timeout=2, entry_timeout=2)
backend.close()
assert cam.closed and 0x11 in cam.calls and 0x40000000 in cam.calls and 6 in cam.calls
print("GUEST FUSE PASSED: mounted by UID 1000, PTP reads, writes, unmount")
