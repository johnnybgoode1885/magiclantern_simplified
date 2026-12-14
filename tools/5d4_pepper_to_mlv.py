"""Wrap verified 5D IV Pepper RAW12 captures in a diagnostic MLV."""

import argparse
import hashlib
import json
import statistics
import struct
from pathlib import Path


WIDTH, HEIGHT, PITCH = 4104, 2166, 6156
FRAME_BYTES = PITCH * HEIGHT
CFA_PATTERNS = ("RGGB", "GRBG", "GBRG", "BGGR")
# The 4104 x 2166 Pepper raster starts on a green photosite with blue to its
# right (GBRG). Evidence: equal means and the strongest correlation on the
# (0,0)/(1,1) sites in three captured frames, and an orange browser icon in
# PEPPER-REDIRECT-HOOKS.RAW that only renders orange with R at (1,0).
DEFAULT_CFA = "GBRG"

# On-disk structures from mlv_rec/mlv.h and the 32-bit raw_info_t in raw.h.
MLVI = struct.Struct("<4sI8sQHHIHHIIII")
RAWI = struct.Struct("<4sIQHH40i")
IDNT = struct.Struct("<4sIQ32sI32s")
VIDF = struct.Struct("<4sIQIHHHHI")


def wrap_burst(trace, frame_paths, output, cfa, black, white):
    records = json.loads(trace.read_text())["raw_progress"]["pepper_burst"]
    if len(records) < 1 or len(records) != len(frame_paths):
        raise ValueError(f"trace lists {len(records)} frames but {len(frame_paths)} files were given")
    if any(record["state"] != "reader complete" or record["saved_bytes"] != FRAME_BYTES
           for record in records):
        raise ValueError("every traced frame must be a completed, saved RAW12 frame")
    if cfa not in CFA_PATTERNS or not 0 <= black < white <= 4095:
        raise ValueError("expected a supported Bayer pattern and ordered 12-bit black/white levels")

    # Relative timestamps from the writer hook, handling 32-bit clock wrap.
    offsets = [0]
    for previous, current in zip(records, records[1:]):
        step = (current["writer_tick_us"] - previous["writer_tick_us"]) & 0xffffffff
        if not 1 <= step < 0x80000000:
            raise ValueError("writer timestamps are not in capture order")
        offsets.append(offsets[-1] + step)
    steps = [b - a for a, b in zip(offsets, offsets[1:])]
    # A single frame has no measured interval; record Canon's nominal 25 fps.
    interval = round(statistics.median(steps)) if steps else 40_000

    guid_hash = hashlib.sha256()
    for path in frame_paths:
        if path.stat().st_size != FRAME_BYTES:
            raise ValueError(f"{path}: expected {FRAME_BYTES} bytes of RAW12")
        guid_hash.update(path.read_bytes())
    guid = struct.unpack_from("<Q", guid_hash.digest())[0]
    cfa_value = int.from_bytes(bytes("RGB".index(color) for color in cfa), "little")
    # Match the 5D4 D65 matrix in src/raw.c. Dynamic range remains unknown.
    color = (6446, -366, -864, -4436, 12204, 2513, -952, 2496, 6348)
    matrix = tuple(v for coefficient in color for v in (coefficient, 10000))
    raw_info = (1, 0, HEIGHT, WIDTH, PITCH, FRAME_BYTES, 12, black, white,
                0, 0, WIDTH, HEIGHT, 0, 0, HEIGHT, WIDTH, 0, 1, cfa_value, 21, *matrix, 0)

    with output.open("xb") as movie:
        movie.write(MLVI.pack(b"MLVI", MLVI.size, b"v2.0", guid, 0, 1, 0, 1, 0,
                              len(frame_paths), 0, 1_000_000, interval))
        movie.write(RAWI.pack(b"RAWI", RAWI.size, 0, WIDTH, HEIGHT, *raw_info))
        movie.write(IDNT.pack(b"IDNT", IDNT.size, 0, b"Canon EOS 5D Mark IV", 0x80000349, b""))
        for number, (offset, path) in enumerate(zip(offsets, frame_paths)):
            movie.write(VIDF.pack(b"VIDF", VIDF.size + FRAME_BYTES, offset, number, 0, 0, 0, 0, 0))
            movie.write(path.read_bytes())
    return offsets


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path, help="USB probe JSON containing the burst timestamps")
    parser.add_argument("frames", type=Path, nargs="+", help="RAW12 files in capture order")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cfa", choices=CFA_PATTERNS, default=DEFAULT_CFA,
                        help=f"Bayer phase of the raster origin (default {DEFAULT_CFA})")
    parser.add_argument("--black", type=int, default=512,
                        help="black level in RAW12 codes (default 512, provisional)")
    parser.add_argument("--white", type=int, default=4095, help="white level in RAW12 codes")
    args = parser.parse_args()
    try:
        wrap_burst(args.trace, args.frames, args.output, args.cfa, args.black, args.white)
    except (KeyError, ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
