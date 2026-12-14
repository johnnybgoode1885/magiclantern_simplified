"""Guest-only SuperSpeed camera fixture. No listener or physical USB device."""
import ctypes.util
import importlib
import os
from pathlib import Path
import socket
import struct
import threading
import time

if not Path("/ptp-test-guest").is_file() or os.getppid() != 1:
    raise SystemExit("run only with ptp_qemu.py")

# The minimal guest has no ldconfig. Load the same libusb in both backends.
ctypes.util.find_library = lambda name: "libusb-1.0.so.0" if name == "usb-1.0" else None
raw = importlib.import_module("5d4_stream")
webcam = importlib.import_module("5d4_webcam")
from usb5d4_ptp import PTP

ROOT = Path("/sys/devices/platform/vhci_hcd.0")
# Synthetic SuperSpeed PTP device. Keep the USB IDs used by discovery.
DEVICE = struct.pack("<BBHBBBBHHHBBBB", 18,1,0x300,0,0,0,9,0x04a9,0x3281,0x201,0,0,0,1)
def endpoint(address, kind, packet, interval, burst, periodic):
    return struct.pack("<BBBBHBBBBBH", 7,5,address,kind,packet,interval,6,48,burst,0,periodic)

CONFIG = (bytes((9,2,57,0,1,1,0,128,50)) + bytes((9,4,0,0,3,6,1,1,0))
          + endpoint(129,2,1024,0,3,0) + endpoint(2,2,1024,0,3,0)
          + endpoint(131,3,16,8,0,16))
BOS = bytes((5,15,22,0,2, 7,16,2,0,0,0,0, 10,16,3,0,14,0,1,8,128,0))


def control(setup):
    typ, code, value, _, size = struct.unpack("<BBHHH", setup)
    if typ == 0x80 and code == 6:
        return {1: DEVICE, 2: CONFIG, 15: BOS}.get(value >> 8, b"")[:size]
    if typ in (0x80, 0x81, 0x82) and not code:
        return b"\0\0"[:size]
    if typ == 0x80 and code == 8:
        return b"\1"
    if typ == 0x81 and code == 10:
        return b"\0"
    return b""


def read_exact(sock, count):
    data = bytearray()
    while len(data) < count:
        part = sock.recv(count - len(data))
        if not part:
            raise EOFError
        data.extend(part)
    return bytes(data)


class Camera:
    def __init__(self):
        self.opened = self.streaming = False
        self.packets = []
        self.consumed = 0
        self.wrong_tid = self.truncate = self.native = False
        self.pairs = 0
        self.preview = 0
        self.fail = None
        self.reads = []
        self.stops = self.closes = 0

    def command(self, data):
        size, kind, opcode, tid = struct.unpack_from("<IHHI", data)
        assert not self.packets and size == len(data) and kind == 1
        params = ()
        result = raw.OK
        if opcode == 0x1002:
            assert not self.opened and tid == 0 and data[12:] == struct.pack("<I", 1)
            self.opened = True
            self.tid = 0
        else:
            assert self.opened and tid == self.tid + 1
            self.tid = tid
            if opcode == 0x1003:
                assert not self.streaming and len(data) == 12
                self.opened = False
                self.closes += 1
            elif opcode == 0x1004:
                self.payload(opcode, tid, struct.pack("<3I", 2, 1, 2))
                if self.wrong_tid:
                    tid += 1
            else:
                assert opcode == raw.OP
                page, = struct.unpack("<I", data[12:])
                if page == raw.START:
                    assert not self.streaming
                    self.streaming = True
                    self.seq = 0
                    params = raw.MAGIC
                elif page == raw.NEXT:
                    if not self.streaming:
                        result = 0x2002
                    else:
                        self.seq += 1
                        pattern = bytes([self.seq]) * raw.SIZE
                        params = (page, self.seq, self.seq * 40000, 12300, raw.fingerprint(pattern))
                        self.payload(opcode, tid, pattern)
                elif page == raw.STOP:
                    assert self.streaming
                    self.streaming = False
                    self.stops += 1
                    params = (page,)
                elif page in (0x4c4a5000, 0x4c4a5001, 0x4c4a5002):
                    mirror = importlib.import_module("5d4_lj_mirror")
                    if page == mirror.ARM:
                        params = (page, 3, mirror.CAP)
                        self.mirror_index = 0
                    elif page == mirror.NEXT:
                        i = self.mirror_index
                        if i == len(self.blocks):
                            params = (page, 3, i, 0, 0)
                        else:
                            body = self.blocks[i]
                            pad = bytes(int((len(body) + 12) % 512 == 0))
                            params = (page, 2, i, len(body), mirror.fingerprint(body))
                            self.payload(opcode, tid, body + pad)
                            self.mirror_index += 1
                    else:
                        self.mirror_stopped = True
                        params = (page,)
                elif page == webcam.PAGE:
                    self.preview += 1
                    if self.preview % 3 == 1:
                        params = (page, 0)
                    else:
                        rows = webcam.HEIGHTS[self.preview % 2]
                        params = (page, webcam.WIDTH, rows, webcam.PITCH, 123456)
                        self.payload(opcode, tid, bytes([7]) * (rows * webcam.PITCH))
                else:
                    raise AssertionError(page)
        self.packets.append(struct.pack("<IHHI" + "I" * len(params),
                                        12 + len(params) * 4, 3, result, tid, *params))

    def payload(self, opcode, tid, body):
        data = struct.pack("<IHHI", 12 + len(body), 2, opcode, tid) + body
        self.packets.append(data[:-4] if self.truncate else data)

    def serve(self, sock):
        try:
            queued = None
            while True:
                header = queued or read_exact(sock, 48)
                queued = None
                cmd, seq, _, incoming, ep, _, length = struct.unpack_from(">7I", header)
                assert cmd in (1, 2)
                reply = b""
                done = 0
                if cmd == 1:
                    assert length <= (6 << 20) + 1024 and incoming <= 1
                    packet = b"" if incoming else read_exact(sock, length)
                    if ep == 0:
                        reply = control(header[40:])
                    elif ep == 2 and not incoming:
                        self.command(packet)
                    elif ep == 1 and incoming:
                        assert self.packets
                        self.reads.append(length)
                        # Hold the second 1 MiB response until the final read has
                        # arrived to prove two real URBs are in flight together.
                        left = len(self.packets[0])
                        if (self.native and length == 1 << 20 and length < left < 2 * length
                                and self.consumed >= length):
                            queued = read_exact(sock, 48)
                            task, _, _, incoming2, ep2, _, final = struct.unpack_from(">7I", queued)
                            assert (task, incoming2, ep2) == (1, 1, 1)
                            assert final == (left - length + 1023) & ~1023
                            self.pairs += 1
                        reply = self.packets[0][:length]
                        self.packets[0] = self.packets[0][length:]
                        self.consumed += len(reply)
                        if not self.packets[0]:
                            self.packets.pop(0)
                            self.consumed = 0
                    else:
                        raise AssertionError((ep, incoming))
                    done = len(reply) if incoming else len(packet)
                sock.sendall(struct.pack(">12I", cmd + 2, seq, 0, 0, 0, 0, done, 0, 0, 0, 0, 0))
                if incoming and reply:
                    sock.sendall(reply)
        except (EOFError, BrokenPipeError, ConnectionResetError):
            pass
        except BaseException as error:
            self.fail = error
            raise
        finally:
            sock.close()


def exercise(camera, native):
    camera.native = native
    os.environ["ML5D4_USB_NATIVE"] = str(native)
    lengths = {(raw.OP, raw.NEXT): (raw.SIZE,), (webcam.OP, webcam.PAGE): webcam.SIZES, (0x1004,): (12,)}
    start = len(camera.reads)
    ptp = PTP(lengths)
    try:
        assert ptp.call(raw.OP, raw.NEXT) == (0x2002, b"")
        with raw.Stream(ptp) as stream:
            frames = []
            for i in range(1, 4):
                frames.append(stream.next_frame())
                if i == 2:
                    assert ptp.call(0x1004) == (raw.OK, struct.pack("<3I", 2, 1, 2))
        assert ptp.call(raw.OP, raw.NEXT) == (0x2002, b"")
        for i, frame in enumerate(frames, 1):
            assert frame.sequence == i and frame.data == bytes([i]) * raw.SIZE
        heights = set()
        for _ in range(2):
            preview = webcam.read_preview(ptp)
            heights.add(preview.height)
            assert preview.data == bytes([7]) * (webcam.PITCH * preview.height)
        assert heights == set(webcam.HEIGHTS)
    finally:
        ptp.close()
    assert camera.stops == camera.closes == native + 1
    assert not camera.streaming and not camera.opened
    requests = camera.reads[start:]
    if native:
        assert max(requests) <= 1 << 20 and camera.pairs == 3
    camera.wrong_tid = True
    ptp = PTP(lengths)
    try:
        ptp.call(0x1004)
    except RuntimeError as error:
        assert "out-of-order PTP response" in str(error) and ptp.broken
    else:
        raise AssertionError("accepted a mismatched transaction ID")
    finally:
        ptp.close()
    # No additional command is safe on the broken session. Reset the fixture.
    assert not camera.packets and camera.opened and camera.closes == native + 1
    camera.opened = camera.wrong_tid = False
    # Leave the declared frame length alone but truncate the last USB packet.
    # Both paths must discard the frame without trying to send STOP into the
    # resulting unsynchronized session.
    camera.truncate = True
    ptp = PTP(lengths)
    try:
        with raw.Stream(ptp) as stream:
            stream.next_frame()
    except RuntimeError as error:
        expected = "USB data transfer failed" if native else "unexpected data header"
        assert expected in str(error) and ptp.broken
    else:
        raise AssertionError("accepted a truncated transfer")
    finally:
        ptp.close()
    assert camera.opened and camera.streaming and len(camera.packets) == 1
    assert camera.stops == camera.closes == native + 1
    camera.opened = camera.streaming = camera.truncate = False
    camera.packets.clear()
    print(("native" if native else "PyUSB"), "RAW x3, idle rejection x2, query, STOP, preview x2, CloseSession, TID and short transfer rejection",
          "IN request count", len(requests), "largest", max(requests))


def main():
    status = (ROOT / "status").read_text()
    port = int(next(row.split()[1] for row in status.splitlines() if row.startswith("ss")))
    link, peer = socket.socketpair()
    camera = Camera()
    task = threading.Thread(target=camera.serve, args=(peer,), daemon=True)
    task.start()
    (ROOT / "attach").write_text(f"{port} {link.fileno()} 65544 5")
    link.close()
    try:
        for _ in range(100):
            visible = [p.parent for p in Path("/sys/bus/usb/devices").glob("*/idVendor")
                       if p.read_text().strip() == "04a9"]
            if visible and (visible[0] / "bConfigurationValue").read_text().strip() == "1":
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("synthetic camera did not enumerate")
        assert (visible[0] / "speed").read_text().strip() == "5000"
        print("virtual 04a9:3281 enumerated at 5000 Mbit/s")
        for mode in (0, 1):
            exercise(camera, mode)
        mirror = importlib.import_module("5d4_lj_mirror")
        camera.blocks = [bytes([i+1]) * n for i, n in enumerate(
            (500, 380, 2614708, 1048564, 4096, mirror.CAP))]
        for mode in (0, 1):
            camera.native = mode
            camera.mirror_stopped = False
            os.environ["ML5D4_USB_NATIVE"] = str(mode)
            ptp = PTP(mirror.SIZES)
            try:
                assert list(mirror.blocks(ptp, threading.Event(), 5)) == camera.blocks
                assert camera.mirror_stopped
            finally:
                ptp.close()
            print("variable-length mirror over", "native" if mode else "PyUSB", "passed")
    finally:
        (ROOT / "detach").write_text(str(port))
        task.join(timeout=5)
        assert not task.is_alive() and not camera.fail


if __name__ == "__main__":
    main()
