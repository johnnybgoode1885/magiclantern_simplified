#!/usr/bin/env python3
"""Check a 5D4 4K RAW MLV: block structure, frame order, timing and pixel sanity.

  5d4_mlv_check.py FILE.MLV [--preview out.png]

Reports RAWI geometry, VIDF count, frame-number gaps, timestamp deltas
(expect ~40 ms at 25 fps; multiples mean missed frames), and per-frame
12-bit statistics (all-zero or identical frames indicate a bad capture).
--preview writes a half-size grayscale PNG of frame 0 (GBRG green average).
"""
import argparse, struct, sys, zlib, hashlib
import numpy as np


def unpack12(buf, w, h, pitch):
    """ML/Canon RAW12: three little-endian 16-bit words carry four pixels, MSB first."""
    a = np.frombuffer(buf[: pitch * h], "<u2").reshape(h, pitch // 2)[:, : w * 3 // 4].astype(np.uint16)
    w0, w1, w2 = a[:, 0::3], a[:, 1::3], a[:, 2::3]
    out = np.empty((h, w), np.uint16)
    out[:, 0::4] = w0 >> 4
    out[:, 1::4] = ((w0 & 0xF) << 8) | (w1 >> 8)
    out[:, 2::4] = ((w1 & 0xFF) << 4) | (w2 >> 12)
    out[:, 3::4] = w2 & 0xFFF
    return out


def png(path, img):
    img = img.astype(np.uint8)
    raw = b"".join(b"\0" + row.tobytes() for row in img)
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", img.shape[1], img.shape[0], 8, 0, 0, 0, 0))
                          + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mlv")
    ap.add_argument("--preview")
    a = ap.parse_args()
    data = open(a.mlv, "rb").read()
    off, frames, rawx, aflg, info = 0, [], [], [], {}
    while off + 16 <= len(data):
        kind = data[off:off + 4].decode("latin1")
        size = struct.unpack_from("<I", data, off + 4)[0]
        if size < 16 or off + size > len(data):
            print(f"truncated/bad block {kind!r} at {off} size {size}")
            break
        if kind == "MLVI":
            info["frames_hdr"] = struct.unpack_from("<I", data, off + 36)[0]
            fps_nom, fps_denom = struct.unpack_from("<II", data, off + 44)
            if fps_nom and fps_denom:
                info["frame_ms"] = 1000 * fps_denom / fps_nom
        elif kind == "RAWI":
            xres, yres = struct.unpack_from("<HH", data, off + 16)
            ri = off + 20
            height, width, pitch, fsize, bpp, black, white = struct.unpack_from("<iiiiiii", data, ri + 8)
            cfa = struct.unpack_from("<I", data, ri + 0x68 + 4)[0] if False else None
            info.update(xres=xres, yres=yres, width=width, height=height, pitch=pitch, bpp=bpp, black=black, white=white)
        elif kind == "VIDF":
            ts, num = struct.unpack_from("<QI", data, off + 8)
            pad = struct.unpack_from("<I", data, off + 28)[0]
            frames.append((num, ts, off + 32 + pad, size - 32 - pad))
        elif kind == "RAWX":
            if size < 56:
                print(f"short RAWX block at {off} size {size}")
            else:
                version, reserved, present = struct.unpack_from("<HHI", data, off + 16)
                values = struct.unpack_from("<IIiiIIQ", data, off + 24)
                rawx.append((off, version, present, values))
        elif kind == "AFLG":
            if size < 52:
                print(f"short AFLG block at {off} size {size}")
            else:
                version, event_type, present = struct.unpack_from("<HHI", data, off + 16)
                aflg.append((off, version, event_type, present))
        off += size
    print(info)
    print(f"VIDF blocks: {len(frames)} (header says {info.get('frames_hdr')})")
    if rawx:
        masks = sorted({entry[2] for entry in rawx})
        versions = sorted({entry[1] for entry in rawx})
        print(f"RAWX blocks: {len(rawx)} versions {versions} availability masks {[hex(m) for m in masks]}")
        if len(rawx) != len(frames):
            print("RAWX/VIDF count mismatch; inspect frame association before using metadata")
        sentinels = (0xffffffff, 0xffffffff, -0x80000000, -0x80000000,
                     0xffffffff, 0xffffffff)
        invalid = [(off, i) for off, version, mask, values in rawx
                   for i, sentinel in enumerate(sentinels)
                   if not (mask & (1 << i)) and values[i] != sentinel]
        if invalid:
            print(f"RAWX unset fields without sentinels: {len(invalid)} (first at {invalid[0][0]})")
        if any(version != 1 for _, version, _, _ in rawx):
            print("RAWX contains an unknown version; decode fields with its matching schema")
    if aflg:
        from collections import Counter
        versions = sorted({entry[1] for entry in aflg})
        events = dict(sorted(Counter(entry[2] for entry in aflg).items()))
        masks = sorted({entry[3] for entry in aflg})
        print(f"AFLG blocks: {len(aflg)} versions {versions} events {events} availability masks {[hex(m) for m in masks]}")
        if any(version != 1 for _, version, _, _ in aflg):
            print("AFLG contains an unknown version; decode fields with its matching schema")
        if any(mask & 0x29 for _, _, _, mask in aflg):
            print("AFLG contains dynamic-lens, AF-area or physical-switch claims; verify these on 5D4")
    if not frames:
        return 1
    nums = [f[0] for f in frames]
    print("frame numbers consecutive:", nums == list(range(nums[0], nums[0] + len(nums))))
    ts = [f[1] for f in frames]
    d = np.diff(ts) / 1000 if len(ts) > 1 else np.array([])
    if len(d):
        frame_ms = info.get("frame_ms", 40)
        print(f"timestamp deltas ms: min {d.min():.1f} max {d.max():.1f} "
              f"missed-frame gaps {int(np.sum(np.round(d / frame_ms) - 1))} non-monotonic {int(np.sum(d <= 0))}")
    w, h, p = info["width"], info["height"], info["pitch"]
    hashes = set()
    for i, (num, t, start, n) in enumerate(frames):
        buf = data[start:start + n]
        img = (np.frombuffer(buf[: p * h], "<u2").reshape(h, p // 2)[:, :w] if info["bpp"] == 16
               else unpack12(buf, w, h, p))
        hashes.add(hashlib.sha1(buf).hexdigest())
        if i < 3 or i == len(frames) - 1:
            print(f"frame {i}: mean {img.mean():.1f} min {img.min()} max {img.max()} zeros {(img == 0).sum()}")
        if a.preview and i == 0:
            # Greens: (0,0)+(1,1) for 4K GBRG; (0,1)+(1,0) for 1080p 16-bit.
            g = ((img[0::2, 0::2].astype(np.float32) + img[1::2, 1::2]) / 2 if info["bpp"] == 12
                 else (img[0::2, 1::2].astype(np.float32) + img[1::2, 0::2]) / 2)
            g = np.clip((g - info["black"]) / max(1, np.percentile(g, 99.5) - info["black"]), 0, 1) ** (1 / 2.2) * 255
            png(a.preview, g)
    print(f"distinct frames: {len(hashes)} of {len(frames)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
