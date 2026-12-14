#!/usr/bin/env python3
"""Inventory volume evidence in a local 5D4 1.3.3 dump. Never contact USB."""
import argparse
import hashlib
import os
import json
import mmap
from pathlib import Path
import re
import struct

HASHES = {
    "rom": "f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159",
    "ram": os.environ.get("ML_5D4_RAM_SHA256"),
}


def volumes(data):
    # Candidate strings only. Require a complete ASCII or UTF-16LE literal
    # with a NUL before and after to reject most incidental byte patterns.
    roots = {}
    for marker, enc, step in ((b":/", "ascii", 1), (b":\0/\0", "utf-16le", 2),
                              (b":\\", "ascii", 1), (b":\0\\\0", "utf-16le", 2)):
        pos = 0
        while True:
            pos = data.find(marker, pos)
            if pos < 0:
                break
            start = pos - step
            pos += len(marker)
            if start < step or data[start-step:start] != bytes(step):
                continue
            for end in range(pos, min(len(data) - step, pos + 256*step), step):
                if data[end:end+step] != bytes(step):
                    continue
                name = data[start:end].decode(enc, "replace")
                if re.fullmatch(r"[A-Za-z]:[/\\][ -~]*", name):
                    root = name[0].upper() + ":"
                    info = roots.setdefault(root, {"count": 0, "first_offset": hex(start)})
                    info["count"] += 1
                break
    return roots


def fat_candidates(data):
    offsets = []
    # Sector-aligned, uncompressed FAT and exFAT boot records only.
    for m in re.finditer(b"\x55\xaa", data):
        off = m.start() - 510
        if off < 0 or off % 512 or data[off] not in (0xe9, 0xeb):
            continue
        sector = data[off:off+512]
        if sector[3:11] == b"EXFAT   " and 9 <= sector[108] <= 12:
            offsets.append(hex(off))
            continue
        size, cluster, reserved, tables = struct.unpack_from("<HBHB", sector, 11)
        if size in (512, 1024, 2048, 4096) and cluster and not cluster & (cluster-1) and reserved and tables in (1, 2):
            offsets.append(hex(off))
    return offsets


def card_manager(data):
    """Reference RAM4 only. FE23164C matches +12 and follows +4.
    F760 is a selected node, not the base of a CF device array.
    Never treat these saved pointers as live addresses.
    """
    def word(addr):
        if addr < 0 or addr % 4 or addr > len(data)-4:
            raise ValueError("out-of-range RAM4 pointer")
        return struct.unpack_from("<I", data, addr)[0]

    node = word(0xf760)
    records = []
    seen = set()
    while node and node not in seen and len(seen) < 8:
        seen.add(node)
        client = word(node+8)
        driver = word(client+16) if client else 0
        item = {"node": hex(node), "id": word(node+12),
                "client": hex(client), "candidate_driver": hex(driver)}
        if driver and driver == word(0x9444):
            item["matches_sd_slot_zero"] = True
            item["thumb_callbacks"] = [hex(word(driver+i)) for i in (0,4)]
        records.append(item)
        node = word(node+4)
    return {"selected_and_following": records, "sd_slot_zero": hex(word(0x9444)),
            "sd_slot_one": hex(word(0x9448))}


def audit(path, kind):
    with path.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        sha = hashlib.sha256(data).hexdigest()
        if sha != HASHES[kind]:
            raise ValueError(f"{kind} hash mismatch, expected the reference dump")
        result = {"sha256": sha, "roots": volumes(data), "possible_boot_sectors": fat_candidates(data)}
        if kind == "ram":
            result["card_manager"] = card_manager(data)
            result["c_provider_registered"] = bool(struct.unpack_from("<I", data, 0x941c)[0])
        if kind == "rom":
            names = {}
            for name in ("FIO_GetDeviceName", "FIO_IsMounted", "FIO_MountDevice", "FIO_GetCardInfo"):
                off = data.find(b"\0" + name.encode() + b"\0") + 1
                if off > 0:
                    names[name] = {"offset": hex(off), "va": hex(0xfe000000 + off)}
            result["strings_only"] = names
        return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("logs", type=Path, help="reference directory containing ROM1.BIN and RAM4.BIN")
    args = p.parse_args()
    print(json.dumps({k: audit(args.logs / filename, k) for k, filename in
                      (("rom", "ROM1.BIN"), ("ram", "RAM4.BIN"))}, indent=2))
