"""Inside the isolated guest only. Real C service, fake card transport."""
import ctypes as c
import os
import struct
import sys
from mock_ptp import Camera, Transfer
import relay

assert os.path.isfile("/guest-only-5d4")
media = c.CDLL("/mock.so")
media.execute.argtypes = [c.c_uint, c.c_char_p, c.c_int, c.POINTER(Transfer)]
media.execute.restype = media.options.restype = None
cam = Camera(media)
writable = bool(int(sys.argv[1]))
media.options(writable, 0, 0)


import importlib
import socket
import threading
import time
from pathlib import Path
from ptp_guest import Camera as Device, ROOT


class StorageDevice(Device):
    pending = None

    def command(self, packet):
        size, kind, op, tid = struct.unpack_from("<IHHI", packet)
        if op != relay.OP:
            assert not self.pending
            return super().command(packet)
        assert self.opened and not self.packets and size == len(packet)
        if self.pending:
            assert kind == 2 and self.tid == tid
            cmd, data = self.pending, packet[12:]
            self.pending = None
        else:
            assert kind == 1 and self.tid + 1 == tid
            self.tid = tid
            cmd, = struct.unpack("<I", packet[12:])
            data = None
            if cmd == 0x34:
                self.pending = cmd
                return
        code, result = cam.call(op, cmd, upload=data)
        params = cam.last_params
        if cmd in (0x30, 0x32) and code == relay.OK:
            assert cam.call(op, 5)[0] != relay.OK
            assert cam.call(op, 1, upload=b"A:/MLDISK.IMG")[0] != relay.OK
            assert cam.call(op, 0x13)[0] != relay.OK
            print("Disk lease refused competing mount and file operations")
        if result:
            self.payload(op, tid, result)
        self.packets.append(struct.pack("<IHHI" + "I" * len(params),
                                        12 + len(params) * 4, 3, code, tid, *params))


port = int(next(row.split()[1] for row in (ROOT / "status").read_text().splitlines()
                if row.startswith("ss")))
link, peer = socket.socketpair()
device = StorageDevice()
worker = threading.Thread(target=device.serve, args=(peer,), daemon=True)
worker.start()
(ROOT / "attach").write_text(f"{port} {link.fileno()} 65544 5")
link.close()
try:
    for _ in range(100):
        if any(p.read_text().strip() == "04a9" and
               (p.parent / "bConfigurationValue").read_text().strip() == "1"
               for p in Path("/sys/bus/usb/devices").glob("*/idVendor")):
            break
        time.sleep(0.05)
    with importlib.import_module("5d4_control").session() as request:
        relay.mount(request, "A", writable, ["/attach", "0"])
    assert not device.pending and device.closes == 1 and not device.opened
finally:
    (ROOT / "detach").write_text(str(port))
    worker.join(timeout=5)
    assert not worker.is_alive() and not device.fail
assert cam.calls[-1] == 6 and 0x34 in cam.calls and any(i > 0x50000000 for i in cam.calls)
print("CAMERA BOT PASSED", len(cam.calls), "operations")
