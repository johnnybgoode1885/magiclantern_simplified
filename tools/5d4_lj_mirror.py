#!/usr/bin/env python3
"""Mirror the next 5D4 lossless MLV recording to the host over PTP.

Requires paired mlv_lite and rawusb, USB RAW video mode, and the camera's
working lossless recorder. This command never starts or stops the card take.
"""
import argparse
import hashlib
import importlib
import json
import os
from pathlib import Path
import signal
import struct
import sys
import threading
import time
from contextlib import closing
from usb5d4_ptp import PTP, OK

ingest = importlib.import_module("5d4_stream_ingest")
OP, STOP, ARM, NEXT = 0xa1e9, 0x4c4a5000, 0x4c4a5001, 0x4c4a5002
CAP = 6 << 20
SIZES = {(OP, NEXT): range(16, CAP + 2)}
FAULTS = {1: "host fell behind", 2: "invalid block size", 3: "DMA failed", 4: "recorder error"}


def fingerprint(data):
    h = 2166136261
    for i in range(0, len(data), 65536):
        h = ((h ^ data[i]) * 16777619) & 0xffffffff
    return ((h ^ data[-1]) * 16777619) & 0xffffffff


def blocks(ptp, stop, wait):
    code, body = ptp.call(OP, ARM)
    if code != OK:
        raise RuntimeError("mirror unavailable, check paired modules, RAW video mode and memory")
    try:
        if body or ptp.last_params not in ((ARM, 2, CAP), (ARM, 3, CAP)):
            raise RuntimeError("unexpected mirror revision")
        print("Armed. Start and stop the lossless take on the camera.", file=sys.stderr, flush=True)
        deadline = time.monotonic() + wait
        count = 0
        while not stop.is_set():
            code, data = ptp.call(OP, NEXT)
            if code != OK or len(ptp.last_params) != 5:
                raise RuntimeError("mirror ended without a trailer")
            page, state, seq, size, check = ptp.last_params
            if page != NEXT or seq != count or state not in (1, 2, 3, 4):
                raise RuntimeError("bad mirror status or discontinuous block sequence")
            if state == 4:
                raise RuntimeError(FAULTS.get(check, "unknown mirror failure"))
            if not size:
                if data or check:
                    raise RuntimeError("invalid empty mirror response")
                if state == 3:
                    return
                if time.monotonic() > deadline:
                    raise RuntimeError("timed out waiting for recorder blocks")
                time.sleep(0.005 if count else 0.025)
                continue
            pad = int((size + 12) % 512 == 0)
            if (state == 1 or not 16 <= size <= CAP or len(data) != size + pad
                    or (pad and data[-1]) or fingerprint(data[:size]) != check):
                raise RuntimeError("invalid mirror block length or sample fingerprint")
            yield data[:size]
            count += 1
            deadline = time.monotonic() + 15
        raise RuntimeError("host capture interrupted, check the primary card take")
    finally:
        if not ptp.broken:
            code, data = ptp.call(OP, STOP)
            if code != OK or data or ptp.last_params != (STOP,):
                raise RuntimeError("mirror release failed")


def capture(ptp, output, stop, wait=90, strict=False, decoder=None):
    if output.suffix.upper() != ".MLV" or output.exists() or output.is_symlink():
        raise ValueError("use a fresh output name ending in .MLV")
    partial = output.with_suffix(".partial.MLV")
    frames = audio = 0
    with partial.open("xb") as out:
        with closing(blocks(ptp, stop, wait)) as stream:
            for index, data in enumerate(stream):
                if index == 0:
                    hdr = ingest.MLVI.unpack_from(data)
                    if hdr[0] != b"MLVI" or hdr[4:7] != (0, 1, 0) or hdr[7] != 33 or hdr[9]:
                        raise ValueError("invalid first MLV header")
                else:
                    name, n = struct.unpack_from("<4sI", data)
                    if n != len(data) or name not in (b"VIDF", b"AUDF"):
                        raise ValueError("invalid mirror media block")
                    frames += name == b"VIDF"
                    audio += name == b"AUDF"
                if out.write(data) != len(data):
                    raise OSError("short host write")
        if not frames:
            raise ValueError("no video frames received")
        out.seek(36)
        out.write(struct.pack("<II", frames, audio))
        out.flush()
        os.fsync(out.fileno())
    report = ingest.checked_take(partial, strict, decoder)
    if report["frames"] != frames or report["audio_blocks"] != audio:
        raise ValueError("mirror counts differ")
    if output.with_suffix(".M00").exists():
        raise FileExistsError("conflicting M00 split file")
    os.link(partial, output)
    partial.unlink()
    report["pieces"][0]["name"] = output.name
    return report


def compare(mirror, card):
    """Compare all video and PCM bytes, ignoring NULL blocks and VIDF alignment gaps."""
    if mirror.samefile(card):
        raise ValueError("choose two distinct files")
    reports = []
    for path in (mirror, card):
        digest = hashlib.sha256()
        report = ingest.inspect(path, media_hash=digest)
        report.pop("pieces")
        report["media_sha256"] = digest.hexdigest()
        reports.append(report)
    differences = [key for key in reports[0] if reports[0][key] != reports[1][key]]
    if differences:
        raise ValueError("mirror differs from card in " + ", ".join(differences))
    return reports[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("output", type=Path)
    p.add_argument("--wait", type=int, default=90, help="seconds to wait for the first header")
    p.add_argument("--strict", action="store_true", help="require continuous frame cadence")
    p.add_argument("--decoder", type=Path, help="also entropy-decode every frame after the take")
    p.add_argument("--compare", type=Path, metavar="CARD.MLV", help="offline comparison with finalized card take")
    args = p.parse_args()
    if args.compare:
        if args.decoder or args.strict:
            p.error("use the ingest checker separately for strict or decoder checks")
        print(json.dumps(compare(args.output, args.compare), indent=2))
        return
    if not 1 <= args.wait <= 3600:
        p.error("choose a wait between 1 and 3600 seconds")
    stop = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    with closing(PTP(SIZES)) as ptp:
        print(json.dumps(capture(ptp, args.output, stop, args.wait, args.strict, args.decoder), indent=2))


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, ValueError, struct.error, ImportError) as exc:
        sys.exit(str(exc))
