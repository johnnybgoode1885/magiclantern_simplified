#!/usr/bin/env python3
"""Turn 5d4_raw_usb.py --probe-words JSON output from eepprobe into a 256-byte file.
Usage: decode_rows.py output.json eeprom.bin"""
import json, struct, sys

doc = json.load(open(sys.argv[1]))
rows = [[int(w, 16) for w in r] for r in doc["probe_words"]]
data = bytearray(256)
seen = bytearray(256)
for r in rows:
    if r[0] == 0x45455030:
        if r[1] & 0x80000000:
            sys.exit(f"probe refused, status {r[1]:#010x}")
        continue
    if r[0] >> 24 != 0xEE or (r[0] >> 16) == 0xEEED:
        continue
    addr, count = (r[0] >> 8) & 0xFF, r[0] & 0xFF
    chunk = struct.pack("<3I", *r[1:4])[:count]
    data[addr:addr + count] = chunk
    seen[addr:addr + count] = b"\1" * count
missing = seen.count(0)
open(sys.argv[2], "wb").write(data)
print(f"wrote {sys.argv[2]}, {256 - missing} bytes read, {missing} missing")
