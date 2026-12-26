#!/usr/bin/env python3
"""Capture idle 1080p25 Live View RAW frames over the combined 5D4 PTP bridge.

Use a new output file. A matching .jsonl index holds frame timings and
hashes. The files contain Bayer frames only. No changes to camera settings.
"""
import argparse
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import queue
import signal
import struct
import sys
import threading
import time

from usb5d4_ptp import PTP

OP = 0xA1E9
STOP, START, NEXT = 0x53540000, 0x53540001, 0x53540002
ABI = 0x53545201
GEOMETRY = 0x03050E40
WIDTH, HEIGHT, PITCH, BITS, FPS = 1824, 774, 3648, 16, 25
SIZE = PITCH * HEIGHT
MAGIC = (START, ABI, GEOMETRY, FPS, SIZE)
OK = 0x2001
U32 = struct.Struct("<I")
PERIOD = 1_000_000 // FPS
FORMAT = {"format": "5d4-ch8-v1", "width": WIDTH, "height": HEIGHT, "pitch": PITCH,
          "bits": BITS, "endian": "little", "fps": FPS, "layout": "Bayer"}


def fingerprint(data):
    value = 2166136261
    for offset in range(0, SIZE, PITCH * 64):
        value = ((value ^ U32.unpack_from(data, offset)[0]) * 16777619) & 0xffffffff
    return ((value ^ U32.unpack_from(data, SIZE - 4)[0]) * 16777619) & 0xffffffff


@dataclass(frozen=True)
class Frame:
    data: memoryview
    sequence: int
    timestamp_us: int
    delta_us: int
    copy_us: int
    estimated_skips: int
    width = WIDTH
    height = HEIGHT
    pitch = PITCH
    bits = BITS


class Stream:
    """Accepts a PTP transport with call() and last_params for integration."""

    def __init__(self, ptp):
        self.ptp = ptp
        self.sequence = 0
        self.timestamp = 0
        self.last_stamp = None
        self.active = False

    def __enter__(self):
        code, data = self.ptp.call(OP, START)
        if code != OK or data or tuple(self.ptp.last_params) != MAGIC:
            raise RuntimeError("select RAW USB mode and stock 1080p25 movie Live View, recording off")
        self.active = True
        self.sequence = self.timestamp = 0
        self.last_stamp = None
        return self

    def __exit__(self, exc_type, exc, tb):
        if self.active and not getattr(self.ptp, "broken", False):
            self.active = False
            code, data = self.ptp.call(OP, STOP)
            if (code != OK or data or tuple(self.ptp.last_params) != (STOP,)) and exc is None:
                raise RuntimeError("RAW release failed")

    def next_frame(self):
        if not self.active:
            raise RuntimeError("RAW session inactive")
        code, data = self.ptp.call(OP, NEXT)
        params = self.ptp.last_params
        if code != OK or len(data) != SIZE or len(params) != 5:
            raise RuntimeError(f"RAW acquisition failed ({code:#06x}, {len(data)} bytes)")
        tag, sequence, stamp, copy_us, expected = params
        if tag != NEXT or sequence != self.sequence + 1 or copy_us >= 35000:
            raise RuntimeError("invalid RAW sequence or DMA interval")
        if fingerprint(data) != expected:
            raise RuntimeError("RAW sample fingerprint mismatch")
        delta = 0 if self.last_stamp is None else (stamp - self.last_stamp) & 0xffffffff
        if self.last_stamp is not None and not 0 < delta < 3_000_000:
            raise RuntimeError("stale or reversed camera timestamp")
        self.timestamp = stamp if self.last_stamp is None else self.timestamp + delta
        self.sequence, self.last_stamp = sequence, stamp
        estimated_skips = max(0, (delta + PERIOD // 2) // PERIOD - 1)
        return Frame(memoryview(data).toreadonly(), sequence, self.timestamp, delta, copy_us, estimated_skips)


def index_path(path):
    return path.with_name(path.name + ".jsonl")


def receive(ptp, path, frames, stop, progress=None):
    """Queue only host-owned buffers. Bound memory and stop on disk backlog."""
    work = queue.Queue(maxsize=4)
    failures = []
    if index_path(path).exists():
        raise FileExistsError(index_path(path))
    with path.open("xb") as raw, index_path(path).open("x", encoding="ascii") as index:
        print(json.dumps(FORMAT), file=index, flush=True)

        def writer():
            try:
                while True:
                    f = work.get()
                    if f is None:
                        break
                    if raw.write(f.data) != SIZE:
                        raise OSError("short frame write")
                    row = dict(sequence=f.sequence, timestamp_us=f.timestamp_us, delta_us=f.delta_us,
                               copy_us=f.copy_us, estimated_skips=f.estimated_skips,
                               sha256=hashlib.sha256(f.data).hexdigest())
                    print(json.dumps(row), file=index, flush=True)
            except BaseException as error:
                failures.append(error)

        thread = threading.Thread(target=writer, name="5d4-writer")
        thread.start()
        count = skips = 0
        started = time.monotonic()
        try:
            with Stream(ptp) as source:
                while not stop.is_set() and (frames == 0 or count < frames):
                    if failures:
                        raise failures[0]
                    frame = source.next_frame()
                    try:
                        work.put_nowait(frame)
                    except queue.Full as error:
                        raise RuntimeError("disk writer fell behind, stopped at the last queued frame") from error
                    count += 1
                    skips += frame.estimated_skips
                    if progress is not None:
                        progress(frame, skips)
        finally:
            while thread.is_alive():
                try:
                    work.put(None, timeout=0.1)
                    break
                except queue.Full:
                    pass
            thread.join()
            if failures:
                raise failures[0]
            for f in (raw, index):
                f.flush()
                os.fsync(f.fileno())
        elapsed = time.monotonic() - started
        if not count:
            raise RuntimeError("no frames acquired")
        return dict(frames=count, seconds=elapsed, fps=count / elapsed,
                    MBps=count * SIZE / elapsed / 1e6, estimated_skips=skips)


def verify(path, movie=None):
    count = skips = 0
    first = last = None
    with path.open("rb") as raw, index_path(path).open(encoding="ascii") as index:
        if json.loads(next(index, "null")) != FORMAT:
            raise ValueError("unknown RAW index format")
        for line in index:
            record = json.loads(line)
            data = raw.read(SIZE)
            count += 1
            if len(data) != SIZE or record["sequence"] != count or hashlib.sha256(data).hexdigest() != record["sha256"]:
                raise ValueError(f"frame {count}: missing, reordered or corrupt")
            stamp = record["timestamp_us"]
            delta = 0 if last is None else stamp - last
            gap = max(0, (delta + PERIOD // 2) // PERIOD - 1)
            if ((last is not None and not 0 < delta < 3_000_000) or delta != record["delta_us"]
                    or gap != record["estimated_skips"] or not 0 <= record["copy_us"] < 35000):
                raise ValueError(f"frame {count}: invalid timing")
            if movie is not None:
                if first is None:
                    first = stamp
                movie.write(struct.pack("<4sIQIHHHHI", b"VIDF", SIZE + 32,
                                        stamp - first, count - 1, 0, 0, 0, 0, 0))
                movie.write(data)
            last = stamp
            skips += gap
        if not count or raw.read(1):
            raise ValueError("empty or unindexed RAW file")
    return dict(verified_frames=count, estimated_skips=skips)


def export_mlv(path, output, black=4088, white=16383, cfa="RGGB"):
    """Wrap verified pixel data unchanged, preserving measured time intervals."""
    if not 0 <= black < white <= 65535 or cfa not in ("BGGR", "RGGB", "GRBG", "GBRG"):
        raise ValueError("unsupported Bayer layout or levels")
    if output.exists():
        raise FileExistsError(output)
    frames, remainder = divmod(path.stat().st_size, SIZE)
    if remainder or not 0 < frames <= 0xffffffff:
        raise ValueError("invalid RAW file size")
    # 5D4 D65 (ColorMatrix2 in mlv_rec/dng/camera_id.h), as in src/raw.c.
    # Sensor offsets are unknown. White remains provisional for the 16-bit container.
    color = (6446, -366, -864, -4436, 12204, 2513, -952, 2496, 6348)
    matrix = tuple(v for coefficient in color for v in (coefficient, 10000))
    phase = int.from_bytes(bytes("RGB".index(c) for c in cfa), "little")
    raw_info = (1, 0, HEIGHT, WIDTH, PITCH, SIZE, BITS, black, white,
                0, 0, WIDTH, HEIGHT, 0, 0, HEIGHT, WIDTH, 0, 1, phase, 21, *matrix, 1100)
    with output.open("xb") as movie:
        # Keep videoFrameCount zero in interrupted files until all hashes pass.
        movie.write(struct.pack("<4sI8sQHHIHHIIII", b"MLVI", 52, b"v2.0",
                                int.from_bytes(os.urandom(8), "little"), 0, 1, 0,
                                1, 0, 0, 0, FPS * 1000, 1000))
        movie.write(struct.pack("<4sIQHH40i", b"RAWI", 180, 0, WIDTH, HEIGHT, *raw_info))
        movie.write(struct.pack("<4sIQ32sI32s", b"IDNT", 84, 0, b"Canon EOS 5D Mark IV",
                                0x80000349, b""))
        movie.write(struct.pack("<4sIQ4H4B2h", b"RAWC", 32, 0, 6720, 4480, 100, 0,
                                3, 0, 4, 0, -32768, -32768))
        result = verify(path, movie)
        if result["verified_frames"] != frames:
            raise ValueError("RAW file changed during conversion")
        movie.seek(36)
        movie.write(U32.pack(frames))
        movie.flush()
        os.fsync(movie.fileno())
    return dict(**result, mlv=str(output))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--frames", type=int, default=250, help="default 250, zero until Ctrl-C")
    parser.add_argument("--verify", action="store_true", help="offline hash and timing check")
    parser.add_argument("--mlv", type=Path, help="offline verify and export to a new uncompressed MLV")
    parser.add_argument("--black", type=int, default=4088, help="MLV black level")
    parser.add_argument("--white", type=int, default=16383, help="MLV white level")
    parser.add_argument("--cfa", choices=("BGGR", "RGGB", "GRBG", "GBRG"), default="RGGB")
    args = parser.parse_args()
    if args.mlv:
        print(json.dumps(export_mlv(args.output, args.mlv, args.black, args.white, args.cfa)))
        return
    if args.frames < 0:
        parser.error("frame count cannot be negative")
    if args.verify:
        print(json.dumps(verify(args.output)))
        return
    if args.output.exists() or index_path(args.output).exists():
        parser.error("use a fresh output name")
    stop = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    ptp = PTP({(OP, NEXT): (SIZE,)})
    try:
        print(json.dumps(receive(ptp, args.output, args.frames, stop)))
    finally:
        ptp.close()


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, ImportError, KeyError) as error:
        sys.exit(str(error))
