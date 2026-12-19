"""5D4 direct RAW14 receiver. Use with the matching direct bridge only.

One PTP owner, one in-order outstanding command. Each frame has 2160
rows of 7434 bytes. The DCI crop starts 112 bytes into each row and
occupies 7168 bytes in Canon packed 14-bit order. Keep the padding on
disk to avoid a repack in the transfer loop.
"""
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import struct
import time

OP, KEY = 0xa1ed, 0x52340202
STATUS, PROGRESS = 0xa1e9, 0x52415724
PITCH, ROWS = 7434, 2160
SIZE = PITCH * ROWS


def witness(data):
    h = 2166136261
    for band in range(10):
        for x in range(0, 32, 4):
            for p in (band * 216 * PITCH + 112, (band + 1) * 216 * PITCH - 192):
                h = ((h ^ struct.unpack_from('<I', data, p + x)[0]) * 16777619) & 0xffffffff
    return h


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def record(cam, folder, goal, stop=lambda: False):
    """Run after idle checks and a fresh bridge load. Never retry on lost I/O."""
    require(6 <= goal <= 0x3fffffff, 'invalid frame count')
    folder = Path(folder)
    folder.mkdir()
    cam.inp.reserve_reads(SIZE, 5)
    pending = deque()
    pages = {}
    received = stored = elapsed = 0
    previous = first = last = error = None
    stopping = False

    def status():
        rc, data = cam.call(STATUS, PROGRESS)
        params = cam.last_params
        require(rc == 0x2001 and not data and len(params) == 5 and params[0] == PROGRESS,
                'unexpected recorder status')
        return tuple(params[1:])

    def write(i, data, meta, begin, end):
        if raw.write(data) != SIZE:
            raise OSError('short RAW write')
        if (i + 1) % 32 == 0:
            os.fsync(raw.fileno())
        line = json.dumps([i, begin, end, time.monotonic_ns(), meta]) + '\n'
        index.write(line)
        return i

    def complete():
        nonlocal stored
        require(pending.popleft().result() == stored, 'disk order')
        stored += 1

    def pull(n):
        nonlocal received, previous, first, last, elapsed, stopping
        require(received <= n <= goal and n - received <= 6, 'invalid ring position')
        while received < n:
            if len(pending) >= 3:
                complete()
            i = received
            stopping = stopping or (i > 0 and stop())
            cmd = (OP, KEY, i, 0 if stopping else goal)
            cam.sizes[cmd] = (SIZE,)
            begin = time.monotonic_ns()
            try:
                rc, data = cam.call(*cmd)
            finally:
                cam.sizes.pop(cmd, None)
            end = time.monotonic_ns()
            meta = tuple(cam.last_params)
            require(rc == 0x2001 and len(data) == SIZE and len(meta) == 5
                    and meta[:2] == (SIZE, i), 'invalid RAW response')
            require(witness(data) == meta[3], 'sensor fingerprint mismatch')
            if previous is not None:
                step = (meta[2] - previous[2]) & 0xffffffff
                require(32000 <= step <= 48000 and previous[3] != meta[3],
                        'writer cadence or repeated exposure')
                elapsed += step
            else:
                first = end
            previous, last = meta, end
            pending.append(pool.submit(write, i, data, meta, begin, end))
            received += 1

    with (folder/'frames.raw14').open('xb', buffering=0) as raw, \
         (folder/'index.jsonl').open('x', buffering=1) as index, \
         ThreadPoolExecutor(max_workers=1) as pool:
        deadline = time.monotonic() + 12
        while True:
            page, state, x, y = status()
            if page == 1:
                pages[1] = (state, x, y)
                break
            require(page == 0 and time.monotonic() < deadline, 'progress timeout or stale bridge')
            if state >= 10:
                if error is None and state - 10 > received:
                    try:
                        pull(state - 10)
                    except Exception as exc:
                        if cam.broken:
                            raise
                        error = exc  # stop fetching, let the producer fill and drain
                    deadline = time.monotonic() + 5
                    continue
            else:
                require(state in (1, 2), 'direct submission denied or missing')
            time.sleep(.0005 if received else .005)
        for expected in range(2, 114):
            page, *values = status()
            require(page == expected, 'unexpected status page')
            pages[page] = values
        try:
            attached, ready, sent = pages[113]
            if error:
                raise error
            require(pages[2][0] == KEY and sent == received, 'mode or count mismatch')
            if attached:
                pull(ready)
            while pending:
                complete()
            os.fsync(raw.fileno())
            os.fsync(index.fileno())
            synced = time.monotonic_ns()
        finally:
            if not cam.broken:
                close = status()
                result = dict(goal=goal, received=received, stored=stored, close=close, pages=pages)
                with (folder/'result.json').open('x') as out:
                    json.dump(result, out)
                    out.flush()
                    os.fsync(out.fileno())
                require(close == (0, 5, 0, 0), 'recorder retained buffers')
    require(not state and not pages[2][2] and not pages[108][0] and not pages[108][2]
            and pages[70][0] == stored and pages[110][:2] == [stored, stored] and stored == received == ready
            and stored >= 2 and (stored == goal or stopping), 'incomplete capture')
    return dict(frames=stored, writer_fps=(stored-1)*1e6/elapsed,
                usb_fps=(stored-1)*1e9/(last-first),
                synced_fps=(stored-1)*1e9/(synced-first), stopped=stopping)
