#!/usr/bin/env python3
"""Rolling shutter from a lossless RAW clip of a flickering light. Needs numpy and rawpy.
rolling.py CLIP LIGHT_HZ     rolling.py --test
Hold the camera still on a plain wall, shutter 1/500 or faster. Each frame is divided by the clip's
mean, which removes the wall. The light must not be a multiple of the frame rate: 100 Hz mains light
stands still at 25p and is refused. A dimmed LED or a strobe of known frequency works, and a few
hundred Hz is best, at least two bands must fit. A frequency error of 1% gives a 1% error in the result."""
import sys, importlib.util, pathlib, struct
import numpy as np
def fit(rows, hz, lo=3e-6, hi=60e-6):
    """Line time, share of the variance explained, band depth. rows: frames x lines, black removed."""
    q = rows / rows.mean(0) ; q = q / q.mean(1, keepdims=True) - 1
    n = q.shape[1]; t = np.arange(n) - (n - 1) / 2; total = (q ** 2).sum()
    def explained(lt):
        w = 2 * np.pi * hz * lt * t; A = np.stack([np.ones(n), np.cos(w), np.sin(w)], 1); Q = np.linalg.qr(A)[0]
        return ((q @ Q) ** 2).sum() / max(total, 1e-30)
    for step in (min(2e-7, .1 / (hz * n)), None):
        if step is None: grid = np.linspace(best - last, best + last, 81)
        else: grid = np.arange(lo, hi, step); last = 2 * step
        v = np.array([explained(x) for x in grid]); best = grid[v.argmax()]
    return best, v.max(), np.sqrt(2 * total / q.size)
def clip_rows(path, most=24):
    d = pathlib.Path(path).read_bytes(); here = pathlib.Path(__file__).parent; ns = {}
    src = (here / 'check.py').read_text().split('for path in sys.argv[5:]')[0].replace('host, san, framer, work = sys.argv[1:5]; work = pathlib.Path(work); work.mkdir(parents=True, exist_ok=True)', '')
    exec(src, ns); d, w, h, bits, at = ns['clip'](path); at = at[::max(1, len(at) // most)][:most]
    black = struct.unpack_from('<I', d, d.index(b'RAWI') + 48)[0]
    return np.stack([ns['libraw'](d[a:b], w, h)[:, w // 4:3 * w // 4].mean(1) - black for a, b in at]), h, w
def usable(lt, share, depth, h, hz): return share > .8 and depth > .003 and lt * h * hz > 2 and 3.2e-6 < lt < 59e-6
def test():
    rng = np.random.default_rng(1); worst = 0
    for lt in (8e-6, 14.5e-6, 27.3e-6):
        for hz in (287, 487, 1010):
            for depth in (.02, .3):
                y = np.arange(1080); wall = 2000 + 800 * np.linspace(-1, 1, 1080) ** 2 + 200 * np.sin(y / 17)
                rows = np.stack([wall * (1 + depth * (np.abs(np.sin(np.pi * hz * (y * lt + k / 25))) - .5)) + rng.normal(0, 2, 1080) for k in range(24)])
                got, share, d = fit(rows, hz); e = abs(got / lt - 1); worst = max(worst, e); assert usable(got, share, d, 1080, hz), (lt, hz, depth, got, share, d)
    print(f'18 synthetic clips: worst line time error {worst * 100:.2f}%'); assert worst < .02
    rows = np.stack([wall * (1 + .3 * np.abs(np.sin(np.pi * 100 * (y * 27e-6 + k / 25)))) + rng.normal(0, 2, 1080) for k in range(24)])
    got = fit(rows, 100); assert not usable(*got, 1080, 100); print('100 Hz at 25p refused')
if __name__ == '__main__':
    if sys.argv[1:] == ['--test']: test(); sys.exit()
    hz = float(sys.argv[2]); rows, h, w = clip_rows(sys.argv[1]); lt, share, depth = fit(rows, hz)
    print(f'{sys.argv[1].split("/")[-1]}: {w}x{h}, line {lt*1e6:.2f} us, picture {lt*h*1e3:.2f} ms, band depth {depth*100:.2f}%, explained {share*100:.0f}%:', 'usable' if usable(lt, share, depth, h, hz) else 'NOT USABLE, no clear moving bands')
