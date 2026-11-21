#!/usr/bin/env python3
"""Decode ML/LOGS/MPUBOOT.BIN from the 5D4 startup recorder."""
import argparse
import struct
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("trace", type=Path)
args = parser.parse_args()
data = args.trace.read_bytes()
if len(data) < 8:
    parser.error("short MPU trace")
magic, count = struct.unpack_from("<II", data)
if magic != 0x3155504D or count > 512 or len(data) != 8 + 98 * count:
    parser.error("invalid MPU trace header or length")
for index in range(count):
    direction, length = struct.unpack_from("BB", data, 8 + index * 98)
    if direction > 1 or not 4 <= length <= 96:
        parser.error(f"invalid record {index}")
    packet = data[10 + index * 98:10 + index * 98 + length]
    print(f"{index:03d} {'ICU -> MPU' if direction == 0 else 'MPU -> ICU'}  {packet.hex(' ')}")
