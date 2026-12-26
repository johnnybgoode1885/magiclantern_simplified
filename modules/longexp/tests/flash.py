#!/usr/bin/env python3
"""Lightning look on real frames with drawn flashes. flash.py FRAMES_FLASH WORKDIR CLIP. FRAMES_FLASH reads raw frames like frames.c."""
import sys, pathlib
import numpy as np, subprocess
from concurrent.futures import ThreadPoolExecutor
here = pathlib.Path(__file__).parent; exe, work, path = sys.argv[1:4]; sys.argv = ['x', '-', '-', '-', work]
exec((here / 'check.py').read_text().split('for path in sys.argv[5:]')[0])
d, w, h, bits, at = clip(path); at = at[:30]
with ThreadPoolExecutor(8) as pool: F = np.stack(list(pool.map(lambda a: libraw(d[a[0]:a[1]], w, h), at)))
top = (1 << bits) - 1
def go(f):
    r = subprocess.run([exe, '6', str(bits), str(w), str(h)], input=f.tobytes(), capture_output=True, check=True)
    return int(r.stderr), np.frombuffer(r.stdout, '<u2').reshape(h, w) >> (16 - bits)
k, _ = go(F); print('no flash drawn, found', k); quiet = k
G = F.copy()
bolt = np.zeros((h, w), bool); x = w // 2
for y in range(0, h * 2 // 3): x += (y * 7919 % 5) - 2; bolt[y, x:x+4] = True
G[10][bolt] = top                                                      # narrow bolt
G[20] = np.minimum(G[20] + int(.15 * top), top)                        # whole sky lit
G[21] = np.minimum(G[21] + int(.08 * top), top)
k, out = go(G); want = np.maximum.reduce([F[0], G[10], G[20], G[21]]); print('3 flash frames drawn, found', k); assert k == 3 + quiet and (quiet or (out == want).all())
G = F.copy(); G[0] = np.minimum(G[0] + int(.15 * top), top); k, out = go(G); print('flash in the very first frame, found', k); assert k == 1 + quiet
G = F.copy()
for i in range(30): G[i] = np.minimum(G[i] * (1 + .01 * i), top).astype(np.uint16)
k, _ = go(G); print('slow 30% brightening over 30 frames, found', k)
