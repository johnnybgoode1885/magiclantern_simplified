#!/usr/bin/env python3
"""Forward the Linux removable disk driver to the camera's SCSI handler.
One private card image, one exclusive PTP session. No FUSE mount.
"""
import argparse
import importlib
from pathlib import Path
import socket
import struct
import subprocess
import sys

OP = 0xa1ea
OK = 0x2001
CHUNK = 65536
DEVICE = bytes.fromhex("12 01 0002 00000040 0912 0100 0001 00000001")
CONFIG = bytes.fromhex("090220000101008032 090400000208065000 07058102000200 07050202000200")


class Disk:
    def __init__(self, request):
        self.request = request
        self.broken = self.leased = self.fault = False

    def call(self, command, *, upload=None, read=False):
        if self.broken:
            raise RuntimeError("lost PTP framing")
        self.broken = True
        reply = self.request(OP, command, upload=upload, download=read)
        self.broken = False
        if reply[0] != OK:
            raise RuntimeError(f"camera refused disk command {command:#x}")
        return reply[1], (reply[2] or b"") if read else b""

    def start(self, slot, writable):
        if slot not in ("A", "B") or self.leased:
            raise ValueError("invalid slot or already mounted")
        meta, _ = self.call(0)
        if meta != struct.pack("<III", 0x55534653, 2 if writable else 1, 1):
            raise RuntimeError("select Files and match the USB card writes setting to --writable")
        meta, _ = self.call(7)
        self.leased = True
        if meta != struct.pack("<II", 2 if writable else 1, 1 << 20):
            raise RuntimeError("camera disk transfer window unavailable")
        meta, _ = self.call(0x30 + (slot == "B") + 2 * writable)
        magic, sectors, rw = struct.unpack("<3I", meta)
        if magic != 0x424f5401 or not 2048 <= sectors < 1 << 23 or rw != writable:
            raise RuntimeError("invalid disk identity")
        return sectors

    def stop(self):
        if self.leased and not self.broken:
            self.call(6)
            self.leased = False
        if self.fault:
            raise RuntimeError("card I/O error, check the image offline before reuse")

    def transfer(self, command, data=None, read=False):
        meta, result = self.call(command, upload=data, read=read)
        actual, fault = struct.unpack("<iI", meta)
        self.fault |= bool(fault)
        if actual == -1 and not result:
            return None
        if actual < 0 or actual != (len(result) if read else len(data or b"")):
            raise RuntimeError("invalid BOT transfer count")
        return result

    def control(self, setup, length):
        kind, op, value, index, size = struct.unpack("<BBHHH", setup)
        key = (kind, op)
        count = min(length, size)
        if key == (128, 6) and value in (256, 512):
            return (DEVICE if value == 256 else CONFIG)[:count]
        if key in ((128, 0), (129, 0), (130, 0)):
            return bytes(2)[:count]
        if key in ((128, 8), (129, 10)):
            return bytes([int(kind == 128)])[:count]
        if key == (161, 254) and not value and not index and size == 1:
            return bytes(1)[:count]
        if key in ((0, 9), (1, 11)) or (key == (33, 255) and not (value or index or size)):
            return self.transfer(0x35)
        if key in ((2, 1), (0, 5)):
            return b""
        return None

    def bulk(self, incoming, length, data):
        result = bytearray()
        for offset in range(0, length, CHUNK):
            n = min(CHUNK, length - offset)
            if incoming:
                part = self.transfer(0x50000000 + n, read=True)
                if part is None:
                    return None
                if len(part) > n:
                    raise RuntimeError("oversized camera reply")
                result.extend(part)
                if len(part) < n:
                    break
            elif self.transfer(0x34, data[offset:offset+n]) is None:
                return None
        return bytes(result)


def receive(sock, n):
    data = bytearray()
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            if data:
                raise RuntimeError("short USB/IP transfer")
            return None
        data.extend(part)
    return bytes(data)


def serve(sock, disk):
    while header := receive(sock, 48):
        command, seq, _, incoming, ep, _, length, _, packets = struct.unpack_from(">9I", header)
        status = actual = 0
        payload = b""
        if command == 1:
            if length > 1 << 20 or incoming > 1 or packets not in (0, 0xffffffff):
                raise RuntimeError("invalid local USB request")
            data = b"" if incoming else receive(sock, length)
            if data is None:
                raise RuntimeError("disconnected during OUT")
            if ep == 0:
                result = disk.control(header[40:], length)
            elif (ep, incoming) in ((1, 1), (2, 0)):
                result = disk.bulk(incoming, length, data)
            else:
                result = None
            if result is None:
                status = -32
            elif incoming:
                payload = result
                actual = len(payload)
            else:
                actual = length
        elif command != 2:
            raise RuntimeError("invalid local USB/IP command")
        sock.sendall(struct.pack(">5IiI20x", command + 2, seq, 0, 0, 0, status, actual) + payload)


def mount(request, slot, writable, attach):
    disk = Disk(request)
    local, driver = socket.socketpair()
    try:
        with local, driver:
            sectors = disk.start(slot, writable)
            subprocess.run(attach, stdin=driver, check=True)
            driver.close()
            print(f"{slot}:/MLDISK.IMG · {sectors} sectors · writable={writable}", flush=True)
            serve(local, disk)
    finally:
        disk.stop()


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("slot", choices=["A", "B"])
    p.add_argument("port", type=int, choices=range(128), metavar="HS_PORT")
    p.add_argument("--writable", action="store_true")
    args = p.parse_args()
    helper = Path("/usr/local/libexec/5d4-attach")
    try:
        with importlib.import_module("5d4_control").session() as request:
            mount(request, args.slot, args.writable, ["sudo", "-n", str(helper), str(args.port)])
    except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError, struct.error) as error:
        sys.exit(str(error))
