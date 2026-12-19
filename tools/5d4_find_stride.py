"""Find the real row stride of a skewed 5D4 RAW frame.

A sheared (skewed) image almost always means the frame was decoded with a
row pitch that differs from the stride the RAW writer actually used, for
example a modeled 5680-column wire row when the widened image window also
carries the 88-column gap and the 1344-column AF block.

The search compares each row with the row two below it (same Bayer colour)
at every candidate stride and keeps the stride with the smallest mean
absolute difference. It works on the packed bytes, so it does not need to
know the bit depth: at the correct stride, byte j of both rows describes the
same columns. Give a raw memory dump or one frame cut from a clip.

    python3 tools/5d4_find_stride.py frame.bin --nominal 9940 --span 4096

The result reports the best stride, the shear per row in bytes and in
pixels at 12 and 14 bits, and how clearly it beat the runner-up.
"""
import argparse
import json
import sys

import numpy as np


def score(data, stride, rows, offset=0, sample_bytes=None):
    """Mean absolute byte difference between rows y and y+2 at this stride."""
    width = stride if sample_bytes is None else min(stride, sample_bytes)
    need = offset + (rows + 2) * stride
    if stride <= 0 or need > data.size:
        return None
    total = 0.0
    n = 0
    for y in range(0, rows, max(1, rows // 64)):
        a = data[offset + y * stride: offset + y * stride + width]
        b = data[offset + (y + 2) * stride: offset + (y + 2) * stride + width]
        total += float(np.abs(a.astype(np.int16) - b.astype(np.int16)).mean())
        n += 1
    return total / n if n else None


def find_stride(data, nominal, span, rows, offset=0, sample_bytes=None, step=2):
    lo = max(step, nominal - span)
    hi = nominal + span
    results = []
    for s in range(lo - lo % step, hi + 1, step):
        v = score(data, s, rows, offset, sample_bytes)
        if v is not None:
            results.append((v, s))
    if not results:
        raise ValueError("dump too small for the requested rows and strides")
    results.sort()
    best_v, best = results[0]
    # Runner-up must not be a near multiple/neighbour of the best stride.
    runner = next(((v, s) for v, s in results[1:] if abs(s - best) > 2 * step), results[-1])
    shear = best - nominal
    return {
        "best_stride": best,
        "nominal_stride": nominal,
        "shear_bytes_per_row": shear,
        "shear_px_per_row_14bit": round(shear * 8 / 14, 2),
        "shear_px_per_row_12bit": round(shear * 8 / 12, 2),
        "columns_at_14bit": round(best * 8 / 14, 2),
        "columns_at_12bit": round(best * 8 / 12, 2),
        "best_score": round(best_v, 3),
        "runner_up_stride": runner[1],
        "runner_up_score": round(runner[0], 3),
        "confidence": round(runner[0] / best_v, 2) if best_v else float("inf"),
    }


def synthetic(width_px, rows, pad_bytes, seed=1):
    """Packed-like 14-bit test frame: smooth image plus noise, row stride padded."""
    rng = np.random.default_rng(seed)
    # Vertical edges (columns) that do not move between rows, like a real
    # scene over a few rows, plus per-row noise and a Bayer row offset.
    texture = np.convolve(rng.normal(0, 800, width_px + 16), np.ones(16) / 4, "same")[:width_px]
    out = []
    for y in range(rows):
        row = 4000 + texture * (1 + y / (8.0 * rows)) + (y % 2) * 300 + rng.normal(0, 20, width_px)
        v = np.clip(row, 0, 16383).astype(np.uint32)
        bits = 0
        nbits = 0
        packed = bytearray()
        for p in v:  # MSB-first bit stream, 14 bits per pixel
            bits = (bits << 14) | int(p)
            nbits += 14
            while nbits >= 8:
                nbits -= 8
                packed.append((bits >> nbits) & 0xFF)
        if nbits:
            packed.append((bits << (8 - nbits)) & 0xFF)
        out.append(bytes(packed) + b"\x00" * pad_bytes)
    return np.frombuffer(b"".join(out), dtype=np.uint8)


def selftest():
    # 5680-column modeled row (9940 bytes) but the writer used 6536 columns
    # (144 + 4960 + 88 + 1344): decoding at 9940 shears by 1498 bytes per row.
    data = synthetic(816, 24, 0)  # an eighth of 6536 columns keeps it fast
    true_stride = 816 * 14 // 8
    r = find_stride(data, nominal=true_stride - 40, span=80, rows=16)
    assert r["best_stride"] == true_stride, r
    # Padding to 16 bytes is found too.
    data = synthetic(704, 24, 4)
    r = find_stride(data, nominal=1232, span=40, rows=16)
    assert r["best_stride"] == 704 * 14 // 8 + 4, r
    print("selftest ok")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("dump", nargs="?", help="raw frame or memory dump")
    ap.add_argument("--nominal", type=int, help="stride in bytes the decoder assumed")
    ap.add_argument("--span", type=int, default=2048, help="search +/- this many bytes")
    ap.add_argument("--rows", type=int, default=256, help="rows to compare")
    ap.add_argument("--offset", type=int, default=0, help="byte offset of the first row")
    ap.add_argument("--sample-bytes", type=int, help="compare only this many bytes per row")
    ap.add_argument("--step", type=int, default=2, help="stride step in bytes")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args(argv)
    if a.selftest:
        selftest()
        return 0
    if not a.dump or not a.nominal:
        ap.error("dump and --nominal are required")
    data = np.fromfile(a.dump, dtype=np.uint8)
    print(json.dumps(find_stride(data, a.nominal, a.span, a.rows, a.offset,
                                 a.sample_bytes, a.step), indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
