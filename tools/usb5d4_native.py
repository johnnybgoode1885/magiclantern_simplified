"""An opt-in libusb transport shared by the video tools."""
import ctypes as c
from collections import deque
import weakref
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

    def reserve_reads(self, size, count):
        """Opt in to a fixed pool. Slices keep their own allocation alive."""
        if not 0 < size <= 32 << 20 or not 1 <= count <= 12:
            raise ValueError("invalid read pool")
        self._capacity = (size + 12 + 1023) & ~1023
        self._buffers = deque((bytearray(self._capacity) for _ in range(count)), maxlen=count)

    def read(self, capacity, timeout):
        if not 0 < capacity <= 32 << 20:
            raise ValueError("invalid USB buffer size")
        reuse = capacity == getattr(self, "_capacity", None)
        data = self._buffers.popleft() if reuse and self._buffers else bytearray(capacity)
        buf = (c.c_ubyte * capacity).from_buffer(data)
        n = self.lib.usb5d4_read(self.cam, buf, capacity, timeout)
        if n < 0:
            raise RuntimeError(f"USB data transfer failed ({n})")
        if reuse:
            # The ctypes array is the exporter for every derived payload view.
            # A completion of the USB transfer alone does not release the slot.
            weakref.finalize(buf, self._buffers.append, data)
            return memoryview(buf).cast("B")[:n]
        return memoryview(data)[:n]

    def close(self):
        if self.cam:
            self.lib.usb5d4_close(self.cam)
            self.cam = None
