#!/usr/bin/env python3
"""Checks the picked-pixel looks against numpy on LibRaw's decode. looks.py HOST HOST_SANITIZED WORKDIR CLIP"""
import sys, pathlib, importlib.util, io, os, contextlib
import numpy as np, rawpy
from concurrent.futures import ThreadPoolExecutor
here = pathlib.Path(__file__).parent
src = (here / 'check.py').read_text().split('for path in sys.argv[5:]')[0]
host, san, work, path = sys.argv[1:5]; sys.argv = ['x', host, san, '-', work]; exec(src)
d, w, h, bits, at = clip(path); shift = 16 - bits
with ThreadPoolExecutor(8) as pool: F = np.stack(list(pool.map(lambda a: libraw(d[a[0]:a[1]], w, h), at)))
n = len(F); name = pathlib.Path(path).stem
def size(p):
    b = pathlib.Path(p).read_bytes(); t = {struct.unpack_from('<H', b, 10 + 12*i)[0]: b[18+12*i:22+12*i] for i in range(b[8])}
    return struct.unpack('<I', t[256])[0], struct.unpack('<I', t[257])[0]
def get(mode, exe=host, **env):
    out = pathlib.Path(work) / f'{name}-{mode}-{"-".join(map(str, env.values()))}.dng'
    c, text = run(exe, mode, path, out, **{k: str(v) for k, v in env.items()}); assert c == 0, (env, text)
    W, H = size(out); return picture(out, W, H), text
def cells(count, total, rev):                        # which frame fills each 2-pixel cell
    k = (np.arange(count) * total) // count
    return k[::-1] if rev else k
for dr in range(4):
    got, t = get(3, DIR=dr)
    if dr < 2: k = np.repeat(cells((w + 1)//2, n, dr & 1), 2)[:w]; want = F[k, :, np.arange(w)].T
    else: k = np.repeat(cells((h + 1)//2, n, dr & 1), 2)[-h:] if 0 else np.repeat(cells((h + 1)//2, n, dr & 1), 2)[:h]; want = F[k, np.arange(h), :]
    assert got.shape == (h, w) and (got == want.astype(np.uint32) << shift).all(), ('sweep', dr)
for dr in range(4):
    for slit, pos in ((0, 50), (2, 0), (16, 100), (30, 33)):
        got, t = get(4, DIR=dr, SLIT=slit, AT=pos)
        span, most = (w, 2248) if dr < 2 else (h & ~1, 1264)
        s = max(2, (slit or most // n) & ~1); step = 1
        while -(-n // step) * s > most: step += 1
        x = (span - s) * pos // 100 & ~1; use = list(range(0, n, step)); use = use[::-1] if dr & 1 else use
        want = np.concatenate([F[f][:, x:x+s] if dr < 2 else F[f][x:x+s] for f in use], axis=1 if dr < 2 else 0)
        assert got.shape == want.shape and (got == want.astype(np.uint32) << shift).all(), ('slit', dr, slit, pos)
got, t = get(5); ids = [(2*k+1)*n//18 for k in range(9)]
assert (got == np.median(F[ids], axis=0).astype(np.uint32) << shift).all(); print(name, n, 'frames: sweep, slit-scan (16 settings) and 9-frame median equal numpy;', t.split(', ')[-2:])
black, white = 0, 0
with rawpy.imread(str(pathlib.Path(work) / f'{name}-5-.dng')) as r: black, white = r.black_level_per_channel[0], r.white_level; wb = np.array(r.camera_whitebalance[:3])
mean, _ = get(0); worst = 0
for stops, hor, soft in ((1, 50, 1), (3, 30, 0), (4, 70, 1)):
    g, t = get(2, STOPS=stops, HORIZON=hor, SOFT=soft)
    y = np.arange(h // 2) * 2; half = h * (30 if soft else 6) // 200 + 1
    u = np.clip((half - (y - h * hor // 100)) / (2 * half), 0, 1); gain = 2 ** -(stops * u * u * (3 - 2 * u))
    gain = np.repeat(gain, 2); gain = np.append(gain, 2 ** -0. ) if h & 1 else gain
    want = black + (mean.astype(float) - black) * gain[:h, None]
    q = mean[:h//2*2].reshape(h//2, 2, w//2, 2).max((1, 3)); fine = np.repeat(np.repeat(q < black + .94 * (white - black), 2, 0), 2, 1)
    e = np.abs(g[:h//2*2] - want[:h//2*2])[fine]; tol = 2 + .003 * (want[:h//2*2][fine] - black).clip(0); assert (e <= tol).all(), (stops, hor, e.max())
    burnt = ~fine; worst = max(worst, e.max())
    with rawpy.imread(str(pathlib.Path(work) / f'{name}-2-{stops}-{hor}-{soft}.dng')) as r: assert (r.raw_image == g).all()
print('  graduated filter: gain within', round(float(worst), 1), 'of 65535 of the exact curve;', f'{burnt.mean()*100:.2f}% burnt pixels handled apart')
for mode, env in ((2, {}), (3, {'DIR': 1}), (3, {'DIR': 3}), (4, {'DIR': 0}), (4, {'DIR': 3, 'SLIT': 7}), (5, {})):
    a, _ = get(mode, san, **env, STOPS=2, X=1); b, _ = get(mode, host, **env, STOPS=2, X=2); assert (a == b).all()
def refuse(mode, **env):
    out = pathlib.Path(work) / 'no.dng'; out.unlink(missing_ok=True); c, t = run(san, mode, path, out, **env); assert c == 1 and not out.exists(), t; return t.split(', ')[-1]
print('  sanitizer runs identical; refused:', refuse(5, DENY='1'), '|', refuse(4, STOP='150'), '|', refuse(3, FULL='900000'))

# Double exposure: the clip's first and second half as two clips
def write(frames_at, name, edit=None):
    v = [(k, a, m) for k, a, m in blocks(d) if k == b'VIDF']; base = d[:v[0][1]]; b = bytearray(base) + b''.join(d[a:a+m] for _, a, m in [v[i] for i in frames_at])
    struct.pack_into('<HH', b, 24, 0, 1); struct.pack_into('<I', b, 36, len(frames_at)); q = pathlib.Path(work) / name; q.write_bytes(b); return q
A, B = range(0, 6), range(n - 6, n); pa, pb = write(A, 'da.MLV'), write(B, 'db.MLV'); path = pb
def m16(ix): return ((F[list(ix)].sum(0, dtype=np.uint64) << np.uint64(shift)) + np.uint64(3)) // np.uint64(6)
a16, b16 = m16(A).astype(np.int64), m16(B).astype(np.int64)
for exe in (host, san):
    for how in (0, 1, 2):
        got, t = get(7, exe, OTHER=pa.name and str(pa), BLEND=how) if 0 else (None, None)
        out = pathlib.Path(work) / f'{name}-double{how}.dng'; c, t = run(exe, 7, pb, out, OTHER=str(pa), BLEND=str(how)); assert c == 0, t; got = picture(out, w, h)
        if how == 0: want = np.clip(a16 + b16 - black, 0, 65535)
        elif how == 1: want = (a16 + b16 + 1) // 2
        else:
            H = h // 2 * 2; dq = (a16 - b16)[:H].reshape(H//2, 2, w//2, 2).sum((1, 3)); pick = np.repeat(np.repeat(dq > 0, 2, 0), 2, 1)
            if h & 1: pick = np.vstack([pick, np.repeat((a16 - b16)[-1].reshape(-1, 2).sum(1) > 0, 2)])
            want = np.where(pick, a16, b16)
        assert (got == want).all(), how
print('  double exposure: add, average and lighten equal numpy')
