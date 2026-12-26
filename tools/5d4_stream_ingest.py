#!/usr/bin/env python3
"""Verify and copy finalized Canon 5D4 lossless MLV takes with optional audio.

A path may be a read-only Files mount or a local file. Split M00, M01, ...
pieces are detected from MLVI. Direct --usb-index uses the read-only legacy
MLV operation and only supports one-piece clips. Camera recording must be off.
"""
import argparse
from collections import deque
import hashlib
import json
import errno
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

from usb5d4_ptp import PTP

OP, LIST, READ = 0xA1E9, 0x52415730, 0x46000000
BLOCK = 1 << 20
MLVI = struct.Struct("<4sI8sQHHIHHIIII")
RASTERS = {(2232, 1261), (1920, 1080), (1280, 720), (2232, 936)}
WAVI = (1, 1, 48000, 96000, 2, 16)


PCM_FORMATS = (WAVI, (1, 2, 48000, 192000, 4, 16))
# Fixed clip_data blocks and trailing markers from the 5D4 writer.
METADATA = {b"RTCI": 44, b"EXPO": 40, b"LENS": 96, b"WBAL": 44, b"INFO": 128, b"MARK": 20}


def require(valid, detail):
    if not valid:
        raise ValueError(detail)


def exact(source, count):
    data = source.read(count)
    require(len(data) == count, f"truncated block at {source.tell()}")
    return data


def signature(header):
    kind, size, version, guid, index, total, flags, video, audio, frames, blocks, num, den = MLVI.unpack(header)
    require((kind, size, version.rstrip(b"\0")) == (b"MLVI", MLVI.size, b"v2.0"), "bad MLVI header")
    require(guid and 0 <= index < total <= 100, "invalid clip ID or split count")
    audio_tail = index > 0 and index == total - 1 and audio and blocks
    require(flags == 0 and (frames or audio_tail), "incomplete take or recorder reported a write failure")
    require((video, audio) in ((33, 0), (33, 1)) and num == 25 * den and den, "expected LJ92 25 fps")
    return (guid, total, audio, num, den), index, frames


def check_jpeg(jpeg, width, height):
    # Canon 5D4 FHD recorder emits two interleaved samples per SOF3 column.
    require(jpeg[:2] == b"\xff\xd8", "missing LJ92 SOI")
    cursor, tables, sof = 2, set(), False
    while cursor < 1024:
        require(cursor + 4 <= len(jpeg) and jpeg[cursor] == 255, "bad JPEG section")
        marker, length = struct.unpack_from(">BH", jpeg, cursor + 1)
        require(2 <= length <= min(1024, len(jpeg) - cursor - 2), "invalid JPEG section size")
        section = jpeg[cursor + 4:cursor + 2 + length]
        cursor += length + 2
        if marker == 0xc4:
            while section:
                require(len(section) >= 17 and section[0] in (0, 1) and section[0] not in tables,
                        "bad DC Huffman table")
                tables.add(section[0])
                left = 1
                for n in section[1:17]:
                    left = left * 2 - n
                    require(left > 0, "invalid Huffman code lengths")
                count = sum(section[1:17])
                require(count and count <= 15 and len(section) >= 17 + count and
                        max(section[17:17 + count]) <= 14, "invalid DC category")
                section = section[17 + count:]
        elif marker == 0xc3:
            expected = struct.pack(">BHHB", 14, height, width // 2, 2) + bytes.fromhex("011100021100")
            require(not sof and section == expected, "SOF3 dimensions or precision differ from RAWI")
            sof = True
        elif marker == 0xda:
            require(sof and tables == {0, 1} and section == bytes.fromhex("0201000210010000"),
                    "unsupported lossless scan")
            end = jpeg.find(b"\xff\xd9", cursor)
            require(end > cursor and 0 <= len(jpeg) - end - 2 <= 3, "missing or misplaced JPEG EOI")
            return end + 2
        else:
            raise ValueError("unexpected JPEG marker")
    raise ValueError("missing JPEG scan")


def inspect(path, strict=False, decoder=None, media_hash=None, timeline=None):
    """Bounded memory, validate across splits and hash every byte including warm-up NULL blocks."""
    with path.open("rb") as first:
        clip, part, _ = signature(exact(first, MLVI.size))
    require(part == 0 and path.suffix.upper() == ".MLV", "start with the first .MLV file")
    guid, total, audio, _, _ = clip
    paths = [path] + [path.with_suffix(f".M{i:02d}") for i in range(total - 1)]
    require(not path.with_suffix(f".M{total-1:02d}").exists(), "extra split piece, inspect MLVI fileCount")
    previous, prev_ts, gaps, worst, count = None, None, 0, 0, 0
    audio_bytes = audio_blocks = 0
    pcm = None
    missing_slots = gap_intervals = video_bytes = peak_second = 0
    window = deque(maxlen=25)
    window_bytes = 0
    geometry = None
    pieces = []
    for index, piece in enumerate(paths):
        with piece.open("rb") as f:
            size = os.fstat(f.fileno()).st_size
            mlvi = exact(f, MLVI.size)
            current, actual_index, declared = signature(mlvi)
            require(clip == current and actual_index == index, f"mismatched split {index}")
            digest = hashlib.sha256(mlvi)
            prior_blocks = audio_blocks
            declared_audio = MLVI.unpack(mlvi)[10]
            local_count, rawi, wavi = 0, False, False
            while f.tell() < size:
                offset = f.tell()
                head = exact(f, 16)
                key, length, ts = struct.unpack("<4sIQ", head)
                require(16 <= length <= size - offset, f"bad block size at {piece.name}+{offset}")
                digest.update(head)
                if key == b"NULL":
                    remaining = length - 16
                    while remaining:
                        data = exact(f, min(BLOCK, remaining))
                        digest.update(data)
                        remaining -= len(data)
                    continue
                require(length <= 6 * BLOCK, "unexpectedly large MLV block")
                body = exact(f, length - 16)
                digest.update(body)
                if key == b"RAWI":
                    require(not rawi and length == 180, "bad RAWI block")
                    x, y, api, _, height, width, pitch, uncompressed, bits, black, white = struct.unpack_from("<HH9i", body)
                    require(api == 1 and (x, y) == (width, height) and (x, y) in RASTERS and bits == 14
                            and pitch == x * 14 // 8 and uncompressed == pitch * y
                            and 0 <= black < white <= 16383, "unsupported RAWI")
                    current_geometry = (x, y, bits, black, white)
                    require(geometry is None or geometry == current_geometry, "split RAWI changed")
                    geometry, rawi = current_geometry, True
                elif key == b"VIDF":
                    require(rawi and length >= 32, "missing RAWI or short VIDF")
                    n, _, _, _, _, space = struct.unpack_from("<I4HI", body)
                    require(space < 4096 and space + 16 < len(body), "invalid frame padding")
                    jpeg = body[16 + space:]
                    end = check_jpeg(jpeg, width, height)
                    if media_hash is not None:
                        # Preserve VIDF timestamps, crop, numbering and JPEG.
                        # Ignore only the unused data before the scan.
                        media_hash.update(head)
                        media_hash.update(body[:16])
                        media_hash.update(jpeg)
                    if decoder is not None:
                        decoder(jpeg[:end], width, height)
                    if previous is not None:
                        require(n > previous and ts > prev_ts, "reordered frame or timestamp")
                        gaps += n - previous - 1
                        delta = ts - prev_ts
                        worst = max(worst, delta)
                        # 25p only. Round to the nearest period, independently
                        # of frame IDs (capture drops may never receive an ID).
                        skipped = max(0, (delta + 20000) // 40000 - 1)
                        missing_slots += skipped
                        gap_intervals += int(skipped > 0)
                    else:
                        gaps += n
                    if timeline is not None:
                        timeline.write(f"{count},{n},{ts},{index},{offset},{length}\n")
                    video_bytes += length
                    if len(window) == window.maxlen:
                        window_bytes -= window[0]
                    window.append(length)
                    window_bytes += length
                    if len(window) == window.maxlen:
                        peak_second = max(peak_second, window_bytes)
                    previous, prev_ts = n, ts
                    local_count += 1
                    count += 1
                elif key == b"WAVI":
                    require(audio and not wavi and length == 32, "unexpected WAVI")
                    fmt = struct.unpack("<HHIIHH", body)
                    require(fmt in PCM_FORMATS and pcm in (None, fmt), "unexpected or changed audio format")
                    pcm = fmt
                    wavi = True
                elif key == b"AUDF":
                    require(wavi and length >= 24, "missing WAVI or short AUDF")
                    number, skip = struct.unpack_from("<II", body)
                    samples = len(body) - 8 - skip
                    require(number == audio_blocks and samples > 0 and not samples % pcm[4]
                            and abs(ts - audio_bytes * 1000000 // pcm[3]) <= 1, "bad PCM size or timing")
                    if media_hash is not None:
                        media_hash.update(head)
                        media_hash.update(body)
                    audio_blocks += 1
                    audio_bytes += samples
                elif key in METADATA:
                    require(length == METADATA[key], f"invalid {key!r} size")
                else:
                    require(key in (b"IDNT", b"RAWC"), f"unexpected block {key!r}")
            # Older finalized clips wrote zero even with PCM. A nonzero
            # declaration must match this piece, including an audio-only tail.
            require(rawi and local_count == declared and bool(wavi) == bool(audio)
                    and declared_audio in (0, audio_blocks - prior_blocks), f"unfinalized part {index}")
            require(f.tell() == size and not f.read(1), "file size changed")
            pieces.append(dict(name=piece.name, bytes=size, sha256=digest.hexdigest()))
    require(not audio or audio_blocks, "audio advertised without PCM blocks")
    if strict:
        require(not gaps and worst < 60000, "video cadence or frame gap")
    video_end = prev_ts + 40000
    return dict(missing_time_slots=missing_slots, gap_intervals=gap_intervals,
                video_end_us=video_end, video_bytes=video_bytes,
                required_video_Bps_25p=video_bytes * 25 // count,
                peak_25_frames_bytes=peak_second or None,
                audio_end_minus_video_us=(audio_bytes * 1000000 // pcm[3] - video_end) if audio else None,
                guid=f"{guid:016x}", width=geometry[0], height=geometry[1],
                sof_precision=14, black=geometry[3], white=geometry[4], frames=count,
                missing_ordinals=gaps, longest_interval_us=worst, audio_blocks=audio_blocks,
                audio_channels=pcm[1] if pcm else 0,
                audio_samples=audio_bytes // pcm[4] if pcm else 0, pieces=pieces)


def checked_usb(ptp, page, sizes):
    ptp.sizes = {(OP, page): sizes}
    code, data = ptp.call(OP, page)
    require(code == 0x2001 and len(data) in sizes and
            tuple(ptp.last_params) == (len(data), zlib.crc32(data)), "MLV response or CRC mismatch")
    return bytes(data)


def usb_entry(ptp, index):
    listing = checked_usb(ptp, LIST, range(1, 16385))
    matches = []
    for line in listing.decode("ascii").splitlines():
        if not line:
            continue
        number, size, name = line.split(" ", 2)
        if int(number) == index:
            matches.append((int(size) & 0xffffffff, name))
    require(len(matches) == 1 and matches[0][0] >= 52, "MLV index absent or invalid size")
    return matches[0]


def download(ptp, index, destination):
    require(0 <= index < 255, "MLV index must fit the camera list")
    size, name = usb_entry(ptp, index)
    path = destination / f"take{index:03d}.MLV"
    with path.open("xb") as out:
        for n, offset in enumerate(range(0, size, BLOCK)):
            data = checked_usb(ptp, READ | index << 16 | n, (min(BLOCK, size - offset),))
            if n == 0:
                clip, part, _ = signature(data[:52])
                require(clip[1] == 1 and part == 0, "use a Files mount for split MLVs")
            require(out.write(data) == len(data), "short host write")
        out.flush()
        os.fsync(out.fileno())
    require(usb_entry(ptp, index) == (size, name), "camera file list changed")
    return path


def copy_local(source, directory):
    with source.open("rb") as f:
        clip, part, _ = signature(exact(f, 52))
    require(part == 0 and source.suffix.upper() == ".MLV", "select the first .MLV file")
    require(not source.with_suffix(f".M{clip[1]-1:02d}").exists(), "unexpected extra split")
    output = directory / source.name
    digests = []
    for i in range(clip[1]):
        src = source if i == 0 else source.with_suffix(f".M{i-1:02d}")
        before = src.stat()
        digest = hashlib.sha256()
        with src.open("rb") as inp, (directory / src.name).open("xb") as dest:
            while buf := inp.read(BLOCK):
                digest.update(buf)
                require(dest.write(buf) == len(buf), "short host write")
            require(inp.tell() == before.st_size and src.stat().st_mtime_ns == before.st_mtime_ns,
                    "source changed during copy")
            dest.flush()
            os.fsync(dest.fileno())
        digests.append(digest.hexdigest())
    return output, digests


def checked_take(source, strict, decoder, destination=None, timeline=None):
    if decoder is None:
        return inspect(source, strict, timeline=timeline)
    digest = hashlib.sha256()
    packed = (destination / "frames.raw14").open("xb") if destination else None

    def decode(jpeg, width, height):
        result = subprocess.run([str(decoder.resolve()), str(width), str(height)], input=jpeg,
                                stdout=subprocess.PIPE, timeout=10)
        require(result.returncode == 0 and len(result.stdout) == width * height * 14 // 8,
                "lossless JPEG decode failed")
        digest.update(result.stdout)
        if packed:
            require(packed.write(result.stdout) == len(result.stdout), "short packed RAW14 write")

    try:
        report = inspect(source, strict, decode, timeline=timeline)
        report["raw14_sha256"] = digest.hexdigest()
        if packed:
            packed.flush()
            os.fsync(packed.fileno())
        return report
    finally:
        if packed:
            packed.close()


def publish(path, output):
    try:
        os.link(path, output)
    except OSError as error:
        if error.errno not in (errno.EPERM, errno.EOPNOTSUPP, errno.ENOSYS):
            raise
        # FAT-family destinations may lack hard links. The enclosing
        # directory was just created, but do not replace a competing file.
        with output.open("xb"):
            pass
        os.replace(path, output)


def ingest(source, usb_index, output, strict=False, decoder=None):
    if output is None:
        require(source is not None, "--usb-index requires --output")
        return checked_take(source, strict, decoder)
    # Publish only a verified set, and never overwrite an existing directory.
    output.mkdir(mode=0o700)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        directory = Path(temp)
        original = None
        if usb_index is not None:
            ptp = PTP({})
            try:
                local = download(ptp, usb_index, directory)
            finally:
                ptp.close()
        else:
            local, original = copy_local(source, directory)
        # The packed RAW stream has no timestamps. Keep an exact mapping
        # to the source blocks so playback can preserve capture gaps.
        with (directory / "timeline.csv").open("x", encoding="ascii") as timeline:
            timeline.write("output_index,frame_number,timestamp_us,piece,offset,block_bytes\n")
            report = checked_take(local, strict, decoder, directory, timeline)
            timeline.flush()
            os.fsync(timeline.fileno())
        if original:
            require(original == [p["sha256"] for p in report["pieces"]], "host copy hash mismatch")
        for part in report["pieces"]:
            publish(directory / part["name"], output / part["name"])
        if decoder is not None:
            publish(directory / "frames.raw14", output / "frames.raw14")
        publish(directory / "timeline.csv", output / "timeline.csv")
        with (output / "manifest.json").open("x", encoding="utf8") as manifest:
            print(json.dumps(report, indent=2), file=manifest)
            manifest.flush()
            os.fsync(manifest.fileno())
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sources = ap.add_mutually_exclusive_group(required=True)
    sources.add_argument("source", nargs="?", type=Path, help="first MLV path, mounted or local")
    sources.add_argument("--usb-index", type=int, help="one-piece rawusb MLV index over exclusive USB")
    ap.add_argument("--output", type=Path, help="new host directory for verified files, frame timeline and manifest")
    ap.add_argument("--strict", action="store_true", help="reject missing frame ordinals or intervals >=60 ms")
    ap.add_argument("--decoder", type=Path, help="local 5d4_stream_lj92 executable to validate every pixel "
                                               "and export frames.raw14 with --output")
    args = ap.parse_args()
    print(json.dumps(ingest(args.source, args.usb_index, args.output, args.strict, args.decoder), indent=2))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ImportError, ValueError, RuntimeError, struct.error, subprocess.TimeoutExpired) as error:
        sys.exit(str(error))
