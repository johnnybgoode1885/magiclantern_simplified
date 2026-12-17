"""Thread-safe host encoder for full or DCI-cropped 5D4 Live View frames."""
import ctypes as c
import hashlib
import mmap
from pathlib import Path
import threading

CAPACITY = 48 << 20


class Lossless:
    def __init__(self, dci):
        self.width, self.height = (4096, 2160) if dci else (4104, 2166)
        self.scratch = threading.local()
        lib = c.CDLL(str(Path(__file__).parent / "build/lib5d4lj12.so"))
        self.encode = lib.encode12
        self.encode.argtypes = [c.c_void_p, c.c_size_t, c.c_uint, c.c_uint, c.c_void_p, c.c_size_t]
        self.encode.restype = c.c_size_t
        self.crop = lib.crop12
        self.crop.argtypes = [c.c_void_p, c.c_size_t, c.c_void_p, c.c_size_t]
        self.crop.restype = c.c_int

    def __call__(self, meta, data):
        if len(data) != 6156*2166:
            raise ValueError("wrong RAW12 payload length")
        if not hasattr(self.scratch, "pixels"):
            self.scratch.pixels = c.create_string_buffer(6144*2160)
        src = bytes(data) if memoryview(data).readonly else (c.c_char*len(data)).from_buffer(data)
        if self.width == 4096:
            pixels = self.scratch.pixels
            if not self.crop(src, len(data), pixels, len(pixels)):
                raise ValueError("crop failed")
        else:
            pixels = src
        meta["packed_sha256"] = hashlib.sha256(pixels).hexdigest()
        # Separate allocations remain owned by queued output until the write
        # finishes. C checks capacity, including expansion on noisy inputs.
        storage = mmap.mmap(-1, CAPACITY)
        out = (c.c_ubyte*CAPACITY).from_buffer(storage)
        length = self.encode(pixels, len(pixels), self.width, self.height, out, CAPACITY)
        if not length:
            raise ValueError("lossless frame exceeded buffer")
        meta["encoded_bytes"] = length
        meta["encoded_width"] = self.width
        return memoryview(out).cast("B")[:length]
