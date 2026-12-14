#!/usr/bin/env python3
"""Read a bounded MOV/MP4 sample through standard PTP. No media saved.
Run on an idle camera. Includes card reads and host overhead.
"""
import argparse
import importlib
import time
import usb.core

fetch = importlib.import_module('5d4_ptp_fetch')
MIB = 1 << 20


def benchmark(ptp, handle, size, chunk):
    total = 0
    intervals = []
    def count(data):
        nonlocal total
        total += len(data)
    start = time.monotonic()
    while total < size:
        before = total
        wanted = min(chunk, size - total)
        t = time.monotonic()
        code, _ = ptp.call(0x101b, handle, before, wanted, sink=count)
        intervals.append(time.monotonic() - t)
        if code != 0x2001 or total - before != wanted:
            raise RuntimeError(f'GetPartialObject {code:#x}, received {total-before}/{wanted}')
    elapsed = time.monotonic() - start
    return dict(bytes=total, calls=len(intervals), seconds=round(elapsed, 4),
                MBps=round(total/elapsed/1e6, 2), max_call_ms=round(max(intervals)*1000, 2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mib', type=int, default=128, choices=[32, 64, 128, 256, 512])
    parser.add_argument('--chunk-mib', type=int, default=8, choices=[1, 4, 8, 16, 32])
    parser.add_argument('--compare', action='store_true',
                        help='repeat the sample with 8, 32, 32 and 8 MiB requests')
    args = parser.parse_args()
    cameras = list(usb.core.find(find_all=True, idVendor=0x04a9))
    if len(cameras) != 1 or cameras[0].idProduct != 0x3281:
        parser.error('connect just one Canon 04a9:3281 in PTP mode')
    ptp = fetch.PTP()
    try:
        obj = next((o for o in fetch.objects(ptp)
                    if o['name'].lower().endswith(('.mov','.mp4')) and o['size'] >= 32*MIB), None)
        if obj is None:
            parser.error('no visible MOV/MP4 of at least 32 MiB')
        for chunk in ([8, 32, 32, 8] if args.compare else [args.chunk_mib]):
            result = benchmark(ptp, obj['handle'], min(obj['size'], args.mib*MIB), chunk*MIB)
            print(chunk, 'MiB requests', result, flush=True)
    finally:
        ptp.close()


if __name__ == '__main__':
    main()
