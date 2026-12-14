#!/usr/bin/env python3
"""Inspect 5D4 PTP descriptors from Linux sysfs or the archived 1.3.3 ROM.
No USB interface claim, camera commands, or throughput measurement.
"""
import argparse
import hashlib
import json
from pathlib import Path

ROM_SHA256 = 'f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159'


def endpoints(data):
    result = []
    ptp = False
    last = None
    while data:
        size = data[0]
        if size < 2 or size > len(data):
            raise ValueError('truncated or invalid USB descriptor')
        desc, data = data[:size], data[size:]
        kind = desc[1]
        if kind == 4:
            ptp = desc[5:8] == bytes([6, 1, 1])
        if kind == 0x30 and last is not None and size >= 6:
            last['max_packets_per_burst'] = desc[2] + 1
        last = None
        if kind == 5 and ptp and size >= 7 and desc[3] & 3 == 2:
            last = dict(address=hex(desc[2]), direction='IN' if desc[2] & 128 else 'OUT',
                        packet_bytes=int.from_bytes(desc[4:6], 'little') & 0x7ff)
            result.append(last)
    return result


def inspect_linux(root):
    for device in sorted(root.iterdir()):
        try:
            if (device / 'idVendor').read_text().strip() != '04a9':
                continue
            if (device / 'idProduct').read_text().strip() != '3281':
                continue
            yield dict(port=device.name, speed_Mbit_s=float((device / 'speed').read_text()),
                       bulk=endpoints((device / 'descriptors').read_bytes()))
        except FileNotFoundError:
            continue  # interface entry or disconnected


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rom', type=Path, help='inspect the known 1.3.3 LOGS/ROM1.BIN offline')
    args = parser.parse_args()
    if args.rom:
        data = args.rom.read_bytes()
        if hashlib.sha256(data).hexdigest() != ROM_SHA256:
            parser.error('unrecognized dump, refusing to assume descriptor offsets')
        rows = []
        for mode, offset in [('full', 0xf43b30), ('high', 0xf43b58), ('super', 0xf43b80)]:
            length = int.from_bytes(data[offset+2:offset+4], 'little')
            rows.append(dict(template=mode, offset=hex(offset),
                             bulk=endpoints(data[offset:offset+length])))
    else:
        rows = list(inspect_linux(Path('/sys/bus/usb/devices')))
        if not rows:
            parser.exit(1, 'No 04a9:3281 camera visible in Linux sysfs.\n')
    print(json.dumps(rows, indent=2))


if __name__ == '__main__':
    main()
