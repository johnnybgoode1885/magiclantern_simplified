"""An opt-in libusb transport shared by the video tools."""
import ctypes as c
from pathlib import Path


class Endpoints:
    def __init__(self):
        lib = self.lib = c.CDLL(str(Path(__file__).resolve().parent / "build/libusb5d4.so"))
        lib.usb5d4_open.argtypes = []
        lib.usb5d4_open.restype = c.c_void_p
        lib.usb5d4_close.argtypes = [c.c_void_p]
        lib.usb5d4_close.restype = None
        for fn in (lib.usb5d4_command, lib.usb5d4_read):
            fn.argtypes = [c.c_void_p, c.c_void_p, c.c_int, c.c_uint]
            fn.restype = c.c_int
        self.cam = lib.usb5d4_open()
        if not self.cam:
            raise RuntimeError("could not claim a unique 5D4 PTP interface")

    def write(self, command, timeout):
        return self.lib.usb5d4_command(self.cam, command, len(command), timeout)

    def read(self, capacity, timeout):
        if not 0 < capacity <= 32 << 20:
            raise ValueError("invalid USB buffer size")
        data = bytearray(capacity)
        buf = (c.c_ubyte * capacity).from_buffer(data)
        n = self.lib.usb5d4_read(self.cam, buf, capacity, timeout)
        if n < 0:
            raise RuntimeError(f"USB data transfer failed ({n})")
        return memoryview(data)[:n]

    def close(self):
        if self.cam:
            self.lib.usb5d4_close(self.cam)
            self.cam = None
