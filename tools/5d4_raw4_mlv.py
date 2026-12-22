"""Verify 5d4_raw4.py capture hashes and timestamps, then wrap the take as RAW12 MLV."""
import argparse
import hashlib
import importlib
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from statistics import median

fmt = importlib.import_module("5d4_pepper_to_mlv")


def convert(directory, output, dci=False, recover=False, *, limit=0xf0000000):
    report_path = directory / "summary.json"
    if recover and report_path.exists():
        raise ValueError("recovery is only for interrupted takes without a summary")
    report = None if recover else json.loads(report_path.read_text())
    rows = []
    with (directory / "frames.jsonl").open(encoding="utf-8") as journal:
        for line in journal:
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError as error:
                # Each flushed journal entry ends in a newline. A short write can
                # leave the last object cut off inside a string, literal or field.
                tail = line[error.pos:]
                incomplete = (not tail or error.msg.startswith("Unterminated string")
                              or any(word.startswith(tail) for word in ("null", "false", "true")))
                if recover and not line.endswith("\n") and incomplete:
                    break
                raise
    if len(rows) < 2 or (not recover and (report["issues"] or report["frames"] != len(rows))):
        raise ValueError("incomplete take or reported frame loss")
    if not recover and (report["width"], report["height"], report["pitch"]) != (4104, 2166, 6156):
        raise ValueError("unexpected raster")
    compressed = (directory / "frames.lj92").exists()
    if not recover and compressed != (report.get("codec") == "LJ92"):
        raise ValueError("unexpected frame encoding")
    source = directory / ("frames.lj92" if compressed else "frames.raw")
    w, h, x, y = (4096, 2160, 4, 2) if dci else (4104, 2166, 0, 0)
    pitch = w * 3 // 2
    size = pitch * h
    headers = fmt.MLVI.size + fmt.RAWI.size + fmt.IDNT.size
    starts = [0]
    used = headers
    expected = 0
    for i, row in enumerate(rows):
        if compressed and row["encoded_width"] != w:
            raise ValueError("select the same crop as the lossless capture")
        n = row["encoded_bytes"] if compressed else fmt.FRAME_BYTES
        if not 100 <= n <= 48 << 20:
            raise ValueError("invalid frame length")
        expected += n
        block = fmt.VIDF.size + (n if compressed else size)
        if block + headers > limit:
            raise ValueError("piece too small for one frame")
        if used + block > limit:
            starts.append(i)
            used = headers
        used += block
    actual = source.stat().st_size
    if actual < expected or (not recover and actual != expected):
        raise ValueError("wrong payload length")
    pieces = len(starts)
    starts.append(len(rows))
    if pieces > 101 or (pieces > 1 and output.suffix.upper() != ".MLV"):
        raise ValueError("need an MLV name and at most 100 continuation files")
    paths = [output] + [output.with_suffix(f".M{i:02d}") for i in range(pieces-1)]
    for dest in paths:
        if dest.exists() or dest.is_symlink():
            raise FileExistsError(dest)
    ticks = [0]
    hashes = set()
    for i, row in enumerate(rows):
        if row["index"] != i or row["sha256"] in hashes:
            raise ValueError("duplicate or reordered frame")
        hashes.add(row["sha256"])
        if i:
            step = (row["writer_us"] - rows[i-1]["writer_us"]) & 0xffffffff
            if step != row["delta_us"] or not 35000 <= step <= 45000:
                raise ValueError(f"bad timing at frame {i}")
            ticks.append(ticks[-1] + step)
    fps = (len(rows)-1)*1e6/ticks[-1]
    if fps < 24000/1001:
        raise ValueError("below 23.976 fps")
    guid = int.from_bytes(hashlib.sha256((rows[0]["sha256"] + str(w)).encode()).digest()[:8], "little")
    color = (6446, -366, -864, -4436, 12204, 2513, -952, 2496, 6348)
    matrix = tuple(v for coefficient in color for v in (coefficient, 10000))
    raw_info = (1, 0, h, w, pitch, size, 12, 512, 4095, 0, 0, w, h, 0, 0, h, w,
                0, 1, 0x01000201, 21, *matrix, 0)
    median_send = median(row["send_us"] for row in rows)
    # Verify the entire take in private staging before publishing the main file.
    with TemporaryDirectory(dir=output.parent) as folder, source.open("rb") as src:
        for part, dest in enumerate(paths):
            first, stop = starts[part:part+2]
            with (Path(folder) / dest.name).open("xb") as dst:
                dst.write(fmt.MLVI.pack(b"MLVI", fmt.MLVI.size, b"v2.0", guid, part, pieces,
                                        0, 33 if compressed else 1, 0, stop-first, 0, 25000, 1000))
                dst.write(fmt.RAWI.pack(b"RAWI", fmt.RAWI.size, 0, w, h, *raw_info))
                dst.write(fmt.IDNT.pack(b"IDNT", fmt.IDNT.size, 0, b"Canon EOS 5D Mark IV", 0x80000349, b""))
                for i in range(first, stop):
                    row = rows[i]
                    frame_bytes = row["encoded_bytes"] if compressed else fmt.FRAME_BYTES
                    pixels = src.read(frame_bytes)
                    if len(pixels) != frame_bytes:
                        raise ValueError(f"short frame {i}")
                    if hashlib.sha256(pixels).hexdigest() != row["sha256"] or (not compressed and len(set(pixels[::503])) < 12):
                        raise ValueError(f"bad frame {i}")
                    if compressed and (pixels[:2] != b"\xff\xd8" or pixels[-2:] != b"\xff\xd9"
                                       or pixels[70:79] != b"\xff\xc3\x00\x0e\x0c" + h.to_bytes(2, "big")
                                       + (w//2).to_bytes(2, "big")):
                        raise ValueError(f"unexpected SOF3 geometry at frame {i}")
                    length = len(pixels) if compressed else size
                    dst.write(fmt.VIDF.pack(b"VIDF", fmt.VIDF.size + length, ticks[i], i, x, y, x, y, 0))
                    if dci and not compressed:
                        view = memoryview(pixels)
                        for j in range(y, y+h):
                            start = j * fmt.PITCH + x * 3 // 2
                            dst.write(view[start:start+pitch])
                    else:
                        dst.write(pixels)
        published = []
        try:
            for dest in reversed(paths):
                staged = Path(folder) / dest.name
                dest.hardlink_to(staged)
                published.append((dest, staged))
        except BaseException as error:
            for dest, staged in reversed(published):
                try:
                    if os.path.samestat(dest.lstat(), staged.stat()):
                        dest.unlink()
                except FileNotFoundError:
                    pass
                except OSError as cleanup_error:
                    error.add_note(f"continuation cleanup failed: {cleanup_error}")
            raise
    return {"codec":"LJ92" if compressed else "RAW12", "pieces": pieces, "recovered_prefix":recover, "frames":len(rows), "fps":fps, "size":[w,h], "duration_us":ticks[-1]+40000,
            "median_send_us":median_send}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--dci", action="store_true", help="center crop to 4096x2160 on the host")
    parser.add_argument("--recover-prefix", action="store_true",
                        help="recover consecutive verified RAW12 or LJ92 frames after interruption, without proof of a complete take")
    args = parser.parse_args()
    print(json.dumps(convert(args.directory, args.output, args.dci, args.recover_prefix)))
