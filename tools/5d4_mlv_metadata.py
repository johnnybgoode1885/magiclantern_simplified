#!/usr/bin/env python3
"""Stream MLV block metadata without loading or decoding video frames.

Usage: 5d4_mlv_metadata.py FILE.MLV [FILE.M00 ...]
"""
import argparse
from collections import Counter
import os
import struct


def inspect(path):
    counts = Counter()
    af_events = Counter()
    rawx_masks = Counter()
    af_masks = Counter()
    errors = []
    size = os.path.getsize(path)
    with open(path, "rb") as file:
        offset = 0
        while offset + 16 <= size:
            file.seek(offset)
            header = file.read(16)
            kind, block_size, timestamp = struct.unpack("<4sIQ", header)
            name = kind.decode("ascii", "replace")
            if block_size < 16 or offset + block_size > size:
                errors.append(f"bad {name} size {block_size} at {offset}")
                break
            counts[name] += 1
            if kind == b"RAWX":
                if block_size < 56:
                    errors.append(f"short RAWX at {offset}")
                else:
                    version, reserved, mask = struct.unpack("<HHI", file.read(8))
                    rawx_masks[(version, mask)] += 1
            elif kind == b"AFLG":
                if block_size < 52:
                    errors.append(f"short AFLG at {offset}")
                else:
                    version, event, mask = struct.unpack("<HHI", file.read(8))
                    af_events[(version, event)] += 1
                    af_masks[mask] += 1
            offset += block_size
    if offset != size:
        errors.append(f"trailing {size - offset} bytes after offset {offset}")
    return counts, rawx_masks, af_events, af_masks, errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+")
    args = parser.parse_args()
    failed = False
    for path in args.files:
        counts, rawx, af_events, af_masks, errors = inspect(path)
        print(path)
        print("  blocks:", dict(sorted(counts.items())))
        if rawx:
            print("  RAWX (version, availability):", {str(k): v for k, v in sorted(rawx.items())})
        if af_events:
            print("  AFLG (version, event):", {str(k): v for k, v in sorted(af_events.items())})
            print("  AFLG availability:", {hex(k): v for k, v in sorted(af_masks.items())})
        for error in errors:
            print("  warning:", error)
        failed |= bool(errors)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
