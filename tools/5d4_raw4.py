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
import time

from usb5d4_ptp import PTP, OK

OP = 0xa1ed
HELLO, START, NEXT, STOP, STATS = range(0x52340010, 0x52340015)
SIZE = 6156 * 2166


def command(camera, page, params):
    code, data = camera.call(OP, page)
    if (code != OK or len(camera.last_params) != params or
            len(data) != (SIZE if page == NEXT else 0)):
        raise RuntimeError(f"rejected or malformed RAW4 response {page:x}, {code:x}")
    return camera.last_params, data


def receive(camera, directory, count):
    if not 2 <= count <= 1500:
        raise ValueError("choose 2 to 1500 frames")
    hello, _ = command(camera, HELLO, 5)
    if tuple(hello) != (HELLO, SIZE, 1, 0, 0):
        raise RuntimeError(f"need idle sender and Canon 4K25 recording, got {hello}")
    directory.mkdir()
    if shutil.disk_usage(directory).free < count * SIZE + 64 * 1024**2:
        raise RuntimeError("insufficient disk space")
    pending = deque()
    seen = set()
    issues = []
    previous = None
    with (directory/'frames.raw').open('xb') as raw, (directory/'frames.jsonl').open('x') as log:
        def save(meta, payload):
            digest = hashlib.sha256(payload).hexdigest()
            if digest in seen:
                issues.append([meta['index'], 'identical payload'])
            seen.add(digest)
            if raw.write(payload) != SIZE:
                raise OSError("short frame write")
            print(json.dumps(dict(meta, sha256=digest)), file=log, flush=True)

        with ThreadPoolExecutor(max_workers=1) as output:
            (slots,), _ = command(camera, START, 1)
            try:
                if not 4 <= slots <= 6:
                    raise RuntimeError("unexpected slot count")
                begin = time.monotonic_ns()
                for i in range(count):
                    if len(pending) >= 4:
                        pending.popleft().result()
                    (seq, tick, slot, wait, send), data = command(camera, NEXT, 5)
                    if seq != i or slot >= slots:
                        raise RuntimeError("unexpected sequence or slot")
                    delta = None if previous is None else (tick - previous) & 0xffffffff
                    if delta is not None and not 35000 <= delta <= 45000:
                        issues.append([i, 'writer interval us', delta])
                    previous = tick
                    meta = dict(index=i, writer_us=tick, delta_us=delta, slot=slot,
                                wait_us=wait, send_us=send,
                                host_us=(time.monotonic_ns()-begin)//1000)
                    pending.append(output.submit(save, meta, data))
                end = time.monotonic_ns()
            finally:
                if not camera.broken:
                    stats, _ = command(camera, STOP, 5)
            for future in pending:
                future.result()
        for f in (raw, log):
            f.flush()
            os.fsync(f.fileno())
        durable = time.monotonic_ns()
    status, _ = command(camera, HELLO, 5)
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
