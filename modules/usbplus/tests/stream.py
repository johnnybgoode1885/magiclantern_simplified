"""Cross-compile the production handler and replay its output through PyUSB mocks."""
import argparse
import csv
import importlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
s = importlib.import_module("5d4_stream")
from usb5d4_ptp import PTP, HEADER


def arm(directory, trace):
    binary = directory / "stream-arm"
    cmd = ["arm-none-eabi-gcc", "-Wall", "-Wextra", "-Werror", "-O2", "-std=gnu99",
           "-march=armv7-r", "-nostdlib", "-ffreestanding", "-fno-builtin",
           "-Wl,-e,_start,-Ttext=0x10000000"]
    if trace:
        with trace.open() as f, (directory / "trace.inc").open("w") as out:
            for row in csv.DictReader(f):
                print("{%u,%u,%u}," % (int(row["us"]), int(row["shadow"], 16), int(row["live"], 16)), file=out)
        cmd += ["-DREPLAY", "-I", str(directory)]
    subprocess.run(cmd + [str(HERE / "stream.c"), "-lgcc", "-o", str(binary)], check=True)
    raw = subprocess.check_output(["qemu-arm", "-cpu", "cortex-r5", str(binary)], timeout=10)
    records = list(struct.iter_unpack("<5I", raw))
    assert len(records) == 4 and records[0] == s.MAGIC
    return records


class Wire:
    """Mock the USB boundary below the real transport and receiver."""
    def __init__(self, records, fault=None):
        self.records, self.fault = records, fault
        self.packet = []
        self.calls = []
        self.ptp = PTP.__new__(PTP)
        self.ptp.inp = self.ptp.out = self
        self.ptp.tid = 0
        self.ptp.broken = False
        self.ptp.sizes = {(s.OP, s.NEXT): (s.SIZE,)}

    def write(self, cmd, timeout):
        length, kind, opcode, tid, page = struct.unpack("<IHHII", cmd)
        assert not self.packet and length == len(cmd) and kind == 1 and opcode == s.OP
        assert tid == len(self.calls) + 1
        self.calls.append(page)
        if page == s.START:
            params = self.records[0]
        elif page == s.STOP:
            params = (s.STOP,)
        else:
            assert page == s.NEXT
            seq = self.calls.count(s.NEXT)
            params = self.records[seq]
            data = bytes([0x55 if seq & 1 else 0xaa]) * s.SIZE
            if self.fault == "short":
                data = data[:-1]
            if self.fault == "corrupt":
                data = bytes([0]) + data[1:]
            if self.fault == "sequence":
                params = (s.NEXT, 7, *params[2:])
            self.packet.append(HEADER.pack(s.SIZE + 12, 2, opcode, tid + (self.fault == "data_tid")) + data)
            if self.fault == "reply_tid":
                tid += 1
        self.packet.append(HEADER.pack(12 + len(params) * 4, 3, s.OK, tid) + struct.pack(f"<{len(params)}I", *params))
        return len(cmd)

    def read(self, size, timeout):
        packet = self.packet.pop(0)
        assert size >= len(packet) and size % 1024 == 0
        return packet


def rejects(error, fn):
    try:
        fn()
    except error:
        return
    raise AssertionError("failure not detected")


def check(directory, records):
    path = directory / "frames.raw"
    wire = Wire(records)
    assert s.receive(wire.ptp, path, 3, threading.Event())["frames"] == 3
    assert wire.calls == [s.START, s.NEXT, s.NEXT, s.NEXT, s.STOP]
    assert s.verify(path) == {"verified_frames": 3, "estimated_skips": 0}
    rejects(FileExistsError, lambda: s.receive(wire.ptp, path, 1, threading.Event()))
    movie = directory / "clip.MLV"
    assert s.export_mlv(path, movie)["verified_frames"] == 3
    rejects(FileExistsError, lambda: s.export_mlv(path, movie))
    with movie.open("rb") as file, path.open("rb") as original:
        file.seek(36)
        assert file.read(4) == struct.pack("<I", 3)
        file.seek(52+180+84+32)
        for i in range(3):
            assert struct.unpack("<4sIQIHHHHI", file.read(32)) == (
                b"VIDF", 32+s.SIZE, records[i+1][2] - records[1][2], i, 0, 0, 0, 0, 0)
            assert file.read(s.SIZE) == original.read(s.SIZE)
        assert not file.read(1)
    with path.open("r+b") as output:
        output.seek(1234)
        output.write(b"\0")
    rejects(ValueError, lambda: s.verify(path))
    for fault in ("short", "data_tid", "reply_tid", "corrupt", "sequence"):
        wire = Wire(records, fault)
        with s.Stream(wire.ptp) as source:
            rejects(RuntimeError, source.next_frame)
        broken = fault in ("short", "data_tid", "reply_tid")
        assert wire.ptp.broken == broken
        assert (wire.calls[-1] == s.STOP) != broken
    rollover = records.copy()
    for i, stamp in enumerate([0xfffff000, 40000 - 4096, 160000 - 4096], start=1):
        r = records[i]
        rollover[i] = (r[0], r[1], stamp, *r[3:])
    with s.Stream(Wire(rollover).ptp) as source:
        a, b, c = [source.next_frame() for _ in range(3)]
        assert b.timestamp_us - a.timestamp_us == 40000 and c.estimated_skips == 2
    print("ARM handler, DMA guards, PTP framing, RAW capture, hashes, timestamp wrap and gap detection passed")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--trace", type=Path, help="5D4 1080p25 FHDPOLL.CSV with us,shadow,live")
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as work:
        check(Path(work), arm(Path(work), args.trace))
