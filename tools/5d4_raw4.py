#!/usr/bin/env python3
"""Experimental 5D4.133 stock RAW12 receiver. Never starts Canon recording."""
import argparse
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import time

from usb5d4_ptp import PTP, OK

OP = 0xa1ed
HELLO, START, NEXT, STOP, STATS = range(0x52340010, 0x52340015)
SIZE = 6156 * 2166


def command(camera, page, params):
    code, data = camera.call(OP, page)
    if (code != OK or len(camera.last_params) != params or
            len(data) != (SIZE if page in (NEXT, NEXT+0x20) else 0)):
        raise RuntimeError(f"rejected or malformed RAW4 response {page:x}, {code:x}")
    return camera.last_params, data


def idle_witness(payload):
    h = 0x54414b45
    for i in range(64):
        word, = struct.unpack_from("<I", payload, i*(SIZE//64) & ~3)
        h = ((h*33) ^ word) & 0xffffffff
    return ((h*33) ^ struct.unpack_from("<I", payload, SIZE-4)[0]) & 0xffffffff


def receive(camera, directory, count, *, idle=False, lossless=None):
    shift = 0x20 if idle else 0
    def request(page, params):
        return command(camera, page + shift, params)

    if not 2 <= count <= 1500:
        raise ValueError("choose 2 to 1500 frames")
    hello, _ = request(HELLO, 5)
    if tuple(hello) != (HELLO+shift, SIZE, 1, 0, 0):
        raise RuntimeError(f"need idle sender and Canon 4K25 recording, got {hello}")
    directory.mkdir()
    if shutil.disk_usage(directory).free < count * SIZE + 64 * 1024**2:
        raise RuntimeError("insufficient disk space")
    pending = deque()
    seen = set()
    issues = []
    previous = None
    filename = 'frames.lj92' if lossless else 'frames.raw'
    with (directory/filename).open('xb', buffering=0) as raw, (directory/'frames.jsonl').open('x') as log:
        def prepare(meta, payload):
            if idle and idle_witness(payload) != meta["witness"]:
                raise RuntimeError("RAW12 camera sample mismatch")
            if lossless:
                payload = lossless(meta, payload)
            return meta, payload, hashlib.sha256(payload).hexdigest()

        # Only the single output worker owns this flag. Queued jobs cannot
        # append another frame after a payload, manifest or encoder failure.
        output_failed = False

        def save(future):
            nonlocal output_failed
            if output_failed:
                return
            try:
                write_prepared(future)
            except BaseException:
                output_failed = True
                raise

        def write_prepared(future):
            meta, payload, digest = future.result()
            if digest in seen:
                issues.append([meta['index'], 'identical payload'])
            seen.add(digest)
            if raw.write(payload) != len(payload):
                raise OSError("short frame write")
            print(json.dumps(dict(meta, sha256=digest)), file=log, flush=True)

        with ThreadPoolExecutor(max_workers=3 if lossless else 1) as workers, \
                ThreadPoolExecutor(max_workers=1) as output:
            (slots,), _ = request(START, 1)
            try:
                if not (slots == 2 if idle else 4 <= slots <= 6):
                    raise RuntimeError("unexpected slot count")
                begin = time.monotonic_ns()
                for i in range(count):
                    if pending and (pending[0].done() or len(pending) >= (8 if lossless else 4)):
                        pending.popleft().result()
                    (seq, tick, slot, wait, send), data = request(NEXT, 5)
                    if seq != i or slot >= slots:
                        raise RuntimeError("unexpected sequence or slot")
                    delta = None if previous is None else (tick - previous) & 0xffffffff
                    if delta is not None and not 35000 <= delta <= 45000:
                        issues.append([i, 'writer interval us', delta])
                    previous = tick
                    meta = dict(index=i, writer_us=tick, delta_us=delta, slot=slot,
                                wait_us=wait, send_us=send,
                                host_us=(time.monotonic_ns()-begin)//1000)
                    if idle:
                        meta["witness"] = meta.pop("wait_us")
                    pending.append(output.submit(save, workers.submit(prepare, meta, data)))
                end = time.monotonic_ns()
            except BaseException as error:
                # NEXT may have already closed the take. Never mask the original
                # exception or repeat the stop request after a transport failure.
                if not camera.broken:
                    try:
                        stats, _ = request(STOP, 5)
                    except Exception:
                        if not camera.broken:
                            try:
                                stats, _ = request(STATS, 5)
                            except Exception:
                                stats = None
                        else:
                            stats = None
                    if stats is not None:
                        error.add_note(f"RAW4 final counters {stats}")
                raise
            else:
                try:
                    stats, _ = request(STOP, 5)
                except Exception:
                    # An encoder or output job may already have failed before
                    # STOP ran. Recover its error even when the transfer is over.
                    for future in pending:
                        future.result()
                    raise
            for future in pending:
                future.result()
        for f in (raw, log):
            f.flush()
            os.fsync(f.fileno())
        durable = time.monotonic_ns()
    status, _ = request(HELLO, 5)
    if status[4]:
        issues.append(['pinned buffer, restart camera'])
    if stats[2] or stats[4]:
        issues.append(['pool starvation or lost completion', stats[2], stats[4]])
    if stats[1] < count:
        issues.append(['inconsistent capture count'])
    result = dict(width=4104, height=2166, pitch=6156, format='packed RAW12 GBRG',
                  frames=count, slots=slots, core_stats=stats, issues=issues,
                  receive_MBps=round(count*SIZE*1000/(end-begin), 2),
                  synced_MBps_including_stop=round(count*SIZE*1000/(durable-begin), 2))
    if idle:
        result["source"] = "idle 4K Live View"
        result["idle_stats"] = result.pop("core_stats")
    if lossless:
        encoded_bytes = (directory/filename).stat().st_size
        result.update(codec="LJ92", encoded_width=lossless.width, encoded_height=lossless.height,
                      encoded_bytes=encoded_bytes,
                      compression_ratio=round(count*lossless.width*lossless.height*1.5/encoded_bytes, 4),
                      encoded_MBps=round(encoded_bytes*1000/(end-begin), 2),
                      compression_location="host")
    with (directory/'summary.json').open('x') as f:
        json.dump(result, f, indent=2)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--frames', type=int, default=100)
    args = parser.parse_args()
    cam = PTP({(OP, NEXT): (SIZE,)})
    try:
        report = receive(cam, args.directory, args.frames)
        print(json.dumps(report))
        if report['issues']:
            raise SystemExit(1)
    finally:
        cam.close()
