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
USB_ONLY, DRAIN, USB_ABI = STOP + 3, STOP + 4, 0x554C4A01
CAP = 6 << 20
SIZES = {(OP, NEXT): range(16, CAP + 2)}
FAULTS = {1: "host fell behind", 2: "invalid block size", 3: "DMA failed", 4: "recorder error"}
# Bits above the fault number, set by the camera's recorder (usb_reason in fhd_lj.h).
REASONS = ("Canon recording started", "Canon needed the memory", "DMA fault", "unexpected JPEG table",
           "a block was not accepted", "a write failed", "recorder flagged the clip", "gap in the frame times",
           "a frame was not compressed", "frame buffer full", "a frame was not captured", "sound lost",
           "sound error", "sound shorter than the video", "captured and sent frames differ", "nothing recorded")


def fault_text(code):
    text = FAULTS.get(code & 255, "unknown mirror failure")
    why = [name for i, name in enumerate(REASONS) if code >> (8 + i) & 1]
    return text + (": " + ", ".join(why) if why else "")


def fingerprint(data):
    h = 2166136261
    for i in range(0, len(data), 65536):
        h = ((h ^ data[i]) * 16777619) & 0xffffffff
    return ((h ^ data[-1]) * 16777619) & 0xffffffff


def blocks(ptp, stop, wait, poll=None, usb_only=False):
    page = USB_ONLY if usb_only else ARM
    code, body = ptp.call(OP, page)
    if usb_only and code != OK:
        raise RuntimeError("USB-only start refused. Check guarded core, paired modules, idle 1080p25 Live View, ML RAW lossless 14-bit and pre-record off.")
    if code != OK:
        raise RuntimeError("mirror unavailable, check paired modules, RAW video mode and memory")
    try:
        suffix = (USB_ABI,) if usb_only else ()
        if body or ptp.last_params not in [(page, n, CAP) + suffix for n in (2, 3)]:
            raise RuntimeError("unexpected mirror revision")
        if poll is None and not usb_only:
            print("Armed. Start and stop the lossless take on the camera.", file=sys.stderr, flush=True)
        deadline = time.monotonic() + wait
        count = 0
        while not stop.is_set():
            if poll is not None:
                poll()
            code, data = ptp.call(OP, NEXT)
            if code != OK or len(ptp.last_params) != 5:
                raise RuntimeError("mirror ended without a trailer")
            page, state, seq, size, check = ptp.last_params
            if page != NEXT or seq != count or state not in (1, 2, 3, 4):
                raise RuntimeError("bad mirror status or discontinuous block sequence")
            if state == 4:
                raise RuntimeError(fault_text(check))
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
        if usb_only:
            raise RuntimeError("USB-only capture interrupted. Incomplete MLV retained on PC.")
        raise RuntimeError("host capture interrupted, check the primary card take")
    finally:
        if not ptp.broken:
            code, data = ptp.call(OP, STOP)
            if code != OK or data or ptp.last_params != (STOP,):
                raise RuntimeError("mirror release failed")


def capture(ptp, output, stop, wait=90, strict=False, decoder=None, progress=None, poll=None, usb_only=False):
    if output.suffix.upper() != ".MLV" or output.exists() or output.is_symlink():
        raise ValueError("use a fresh output name ending in .MLV")
    partial = output.with_suffix(".partial.MLV")
    frames = audio = 0
    with partial.open("xb") as out:
        with closing(blocks(ptp, stop, wait, poll, usb_only)) as stream:
            for index, data in enumerate(stream):
                if index == 0:
                    hdr = ingest.MLVI.unpack_from(data)
                    if usb_only and (hdr[8:] != (1, 0, 0, 25000, 1000) or
                                     data[ingest.MLVI.size:ingest.MLVI.size+4] != b"RAWI" or
                                     struct.unpack_from("<HH",data, ingest.MLVI.size + 16) != (2232,1261) or
                                     struct.unpack_from("<iii",data, ingest.MLVI.size + 44) != (14,2048,16383)):
                        raise ValueError("USB-only mode requires 2232 × 1261 RAW14 at 25p with PCM")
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
                if progress is not None:
                    progress(frames, out.tell(), data)
        if not frames:
            raise ValueError("no video frames received")
        out.seek(36)
        out.write(struct.pack("<II", frames, audio))
        out.flush()
        os.fsync(out.fileno())
    report = ingest.checked_take(partial, strict or usb_only, decoder)
    if usb_only and (report["audio_channels"] != 1 or not report["audio_samples"] or
                     abs(report["audio_end_minus_video_us"]) > 42):
        raise ValueError("Missing or misaligned USB audio")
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
