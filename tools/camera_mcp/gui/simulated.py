"""Offline, fixed-gray 2232×1261 SOF3 with silent PCM. Never accesses USB."""
import struct
import time
from .rawusb_session import mirror


def block(tag, body, timestamp=0):
    return struct.pack("<4sIQ", tag, len(body)+16, timestamp) + body


def fixture():
    # Constant predictor and one DC symbol for each of two Canon channels.
    w, h = 2232, 1261
    mlvi = mirror.ingest.MLVI.pack(b"MLVI", 52, b"v2.0", 1, 0, 1, 0, 33, 1, 0, 0, 25000, 1000)
    rawi = block(b"RAWI", struct.pack("<HH9i", w,h,1,0,h,w,w*14//8,w*h*14//8,
                                     14,2048,16383) + bytes(124))
    wavi = block(b"WAVI", struct.pack("<HHIIHH", *mirror.ingest.WAVI))
    yield mlvi + rawi + wavi
    table = b"\x01" + bytes(16)
    jpeg = (bytes.fromhex("ffd8 ffc4 0026 00") + table + b"\x01" + table +
            bytes.fromhex("ffc3 000e 0e") + struct.pack(">HH",h,w//2) +
            bytes.fromhex("02 011100 021100 ffda 000a 0201000210010000") +
            bytes(w*h//8) + bytes.fromhex("ffd9"))
    for n in range(25):
        time.sleep(.04)
        yield block(b"VIDF", struct.pack("<I4HI", n,0,0,0,0,0)+jpeg, n*40000)
        yield block(b"AUDF", struct.pack("<II", n,0)+bytes(3840), n*40000)


class MirrorSource:
    broken = False

    def __init__(self, stop):
        self.stop = stop
        self.blocks = fixture()
        self.count = 0

    def call(self, op, page):
        if page == mirror.USB_ONLY:
            self.last_params = (page, 3, mirror.CAP, mirror.USB_ABI)
        elif page == mirror.ARM:
            self.last_params = (page, 3, mirror.CAP)
        elif page == mirror.NEXT:
            data = None if self.stop.is_set() and self.count>=3 and self.count%2 else next(self.blocks, None)
            if data:
                self.last_params = (page, 2, self.count, len(data), mirror.fingerprint(data))
                self.count += 1
                return mirror.OK, data
            self.last_params = (page, 3, self.count, 0, 0)
        else:
            self.last_params = (page,)
        return mirror.OK, b""
