#!/usr/bin/env python3
"""Time and verify synthetic transfers from the 5D4 rawusb RAM benchmark."""
import argparse
import importlib
import json
import struct
import time

OP, CAPS, BASE = 0xa1e9, 0x5241570f, 0x55420000
CHUNK = 65536
PARTS = (1, 16, 64, 256)


def verify(page, data, chunk=CHUNK):
    n = PARTS[page & 15] * CHUNK // chunk
    if len(data) != n * chunk:
        raise ValueError('incorrect transfer length')
    words = chunk // 4 + 8 * (n - 1)
    pattern = struct.pack('<%dI' % words, *(
        page ^ ((i * 0x9e3779b1) & 0xffffffff) for i in range(words)))
    for i in range(n):
        if bytes(data[i*chunk:(i+1)*chunk]) != pattern[32*i:32*i+chunk]:
            raise ValueError(f'pattern mismatch at part {i}')


def transfer(ptp, page, read_size, opcode=OP, chunk=CHUNK):
    expected = CHUNK * PARTS[page & 15]
    ptp.tid += 1
    cmd = struct.pack('<IHHII', 16, 1, opcode, ptp.tid, page)
    packet = bytearray()
    gaps = []
    start = last = time.perf_counter_ns()
    if ptp.out.write(cmd, timeout=2000) != len(cmd):
        raise RuntimeError('short PTP command')
    while len(packet) < expected + 12:
        part = ptp.inp.read(read_size, timeout=5000)
        now = time.perf_counter_ns()
        if not part:
            raise RuntimeError('empty data read')
        gaps.append(now - last)
        last = now
        packet.extend(part)
        if len(gaps) == 1:
            if len(packet) < 12 or struct.unpack_from('<IHHI', packet) != (expected+12, 2, opcode, ptp.tid):
                raise RuntimeError('no matching PTP data, check idle state and rawusb version')
    response = packet[expected+12:] or ptp.inp.read(1024, timeout=5000)
    end = time.perf_counter_ns()
    if len(response) != 32 or struct.unpack_from('<IHHIII', response) != (32, 3, 0x2001, ptp.tid, page, expected):
        raise RuntimeError('invalid PTP response, transaction or size')
    camera_us, longest_us, lv = struct.unpack_from('<III', response, 20)
    verify(page, memoryview(packet)[12:expected+12], chunk)
    return dict(bytes=expected, seed=(page >> 8) & 255, verified=True, lv=lv,
                host_us=(end-start)//1000, MBps=round(expected*1000/(end-start), 3),
                first_read_us=gaps[0]//1000, max_next_read_us=max(gaps[1:], default=0)//1000,
                reads=len(gaps), read_size=read_size, camera_us=camera_us,
                camera_max_send_us=longest_us)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rounds', type=int, choices=range(1, 33), default=3)
    parser.add_argument('--read-kib', type=int, choices=(64, 256, 1024), default=1024)
    parser.add_argument('--max-kib', type=int, choices=[n*64 for n in PARTS], default=16384)
    parser.add_argument('--repeat', type=int, default=0, metavar='N',
                        help='run only the selected --max-kib size N times, timing verification too')
    args = parser.parse_args()
    if not 0 <= args.repeat <= 255:
        parser.error('--repeat must be 0 to 255')
    import usb.core
    fetch = importlib.import_module('5d4_ptp_fetch')
    cameras = list(usb.core.find(find_all=True, idVendor=0x04a9))
    if len(cameras) != 1 or cameras[0].idProduct != 0x3281:
        parser.error('connect just one 04a9:3281 Canon camera')
    ptp = fetch.PTP()
    try:
        code, _ = ptp.call(OP, CAPS)
        if code != 0x2001 or len(ptp.last_params) < 2 or ptp.last_params[0] != CAPS or not ptp.last_params[1] & 1024:
            raise RuntimeError('RAM benchmark unavailable. Check the loaded rawusb module.')
        if args.repeat:
            mode = PARTS.index(args.max_kib // 64)
            rows = []
            start = time.perf_counter_ns()
            for i in range(args.repeat):
                result = transfer(ptp, BASE | ((i+1) << 8) | mode, args.read_kib * 1024)
                result['elapsed_us'] = (time.perf_counter_ns() - start) // 1000
                rows.append(result)
            for row in rows:
                print(json.dumps(row))
            return
        for r in range(args.rounds):
            for mode, count in enumerate(PARTS):
                if count * 64 <= args.max_kib:
                    page = BASE | ((4*r + mode + 1) << 8) | mode
                    print(json.dumps(transfer(ptp, page, args.read_kib * 1024)), flush=True)
    finally:
        ptp.close()


if __name__ == '__main__':
    main()
