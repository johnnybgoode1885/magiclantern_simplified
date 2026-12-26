#!/usr/bin/env python3
"""Focus stack on a drawn focus pull. stack.py FRAMES WORKDIR CLIP. One frame of a clip is the sharp scene."""
import sys, pathlib, subprocess
import numpy as np
def gaussian_filter(a, s):
    n = int(4 * s + .5); k = np.exp(-.5 * (np.arange(-n, n + 1) / s) ** 2).astype('f4'); k /= k.sum()
    for axis in (0, 1):
        p = np.pad(a, [(n, n) if i == axis else (0, 0) for i in (0, 1)], 'edge')
        a = sum(c * np.take(p, range(i, i + a.shape[axis]), axis) for i, c in enumerate(k))
    return a
here = pathlib.Path(__file__).parent; exe, work, path = sys.argv[1:4]; sys.argv = ['x', '-', '-', '-', work]
exec((here / 'check.py').read_text().split('for path in sys.argv[5:]')[0])
d, w, h, bits, at = clip(path); first = [libraw(d[a:b], w, h) for a, b in at[:12]]; del d
top = (1 << bits) - 1; sharp = np.mean(first, 0).astype('f4'); black = np.percentile(sharp, .1)
def blur(img, s):
    if s < .3: return img
    out = np.empty_like(img)
    for y in (0, 1):
        for x in (0, 1): out[y::2, x::2] = gaussian_filter(img[y::2, x::2], s / 2)
    return out
yy, xx = np.mgrid[0:h, 0:w]
scenes = {'slope': xx / w * 8, 'steps': (xx * 4 // w) * 2. + (yy > h / 2)}
rng = np.random.default_rng(1); good = 0
levels = [blur(sharp, s) for s in range(0, 9)]
def go(frames, level=black):
    p = subprocess.run([exe, '8', str(bits), str(w), str(h), str(int(level))], input=b''.join(f.tobytes() for f in frames), capture_output=True, check=True)
    return (np.frombuffer(p.stdout, '<u2').reshape(h, w) >> (16 - bits)).astype('f4')
def detail(img):
    g = img[::2, ::2]; return np.abs(2 * g[:, 1:-1] - g[:, :-2] - g[:, 2:])
for name, depth in scenes.items():
    frames = []
    for k in range(-1, 10):
        s = np.clip(np.abs(depth - k), 0, 8); lo = np.minimum(s.astype(int), 7); f = s - lo
        img = np.choose(lo, levels[:8]) * (1 - f) + np.choose(lo + 1 - 0, [levels[0]] + levels[1:]) * f
        img += rng.normal(0, 1, img.shape) * np.sqrt(np.maximum(img - black, 0) * .3 + 9)
        frames.append(np.clip(img, 0, top).astype('<u2'))
    out = go(frames); err = lambda a: float(np.sqrt(np.mean((a - sharp) ** 2)))
    single = min(err(f) for f in frames); keep = detail(out).sum() / detail(sharp + 0).sum()
    print(f'{name}: error {err(out):.1f}, best single frame {single:.1f}, focus everywhere {err(frames[0] * 0 + sharp + rng.normal(0, 1, sharp.shape) * np.sqrt(np.maximum(sharp - black, 0) * .3 + 9)):.1f}, detail {keep:.2f}')
    assert err(out) < single * .6
one = np.clip(sharp, 0, top).astype('<u2'); assert (go([one] * 3) == one).all(); print('same frame three times: unchanged')
flat = np.full((h, w), 600, '<u2'); assert (go([flat, flat + 5], 0) == 600).all(); print('flat picture: first frame kept')
# Auto exposure during the pull: the result belongs at the brightest frame's level, without steps between cells.
for name, ramp in {'brighter': np.geomspace(.25, 1, 11), 'darker': np.geomspace(1, .25, 11), 'both': np.r_[np.geomspace(.4, 1, 6), np.geomspace(.9, .3, 5)]}.items():
    for scene, depth in scenes.items():
        frames = []
        for k, g in zip(range(-1, 10), ramp):
            s = np.clip(np.abs(depth - k), 0, 8); lo = np.minimum(s.astype(int), 7); f = s - lo
            img = np.choose(lo, levels[:8]) * (1 - f) + np.choose(lo, levels[1:9]) * f
            img = black + (img - black) * g
            img += rng.normal(0, 1, img.shape) * np.sqrt(np.maximum(img - black, 0) * .3 + 9)
            frames.append(np.clip(img, 0, top).astype('<u2'))
        out = go(frames); low = [out[y:y+64, x:x+64].mean() / sharp[y:y+64, x:x+64].mean() for y in range(0, h - 63, 64) for x in range(0, w - 63, 64)]
        fit = float(np.sum((out - black) * (sharp - black)) / np.sum((sharp - black) ** 2))
        print(f'exposure {name}, {scene}: level {fit:.3f}, 64 pixel areas {min(low):.3f} to {max(low):.3f}, error {err(out):.1f}, detail {detail(out).sum() / detail(sharp).sum():.2f}')
        assert .97 < fit < 1.03 and min(low) > .96 and max(low) < 1.04
# Lens breathing: the view grows a little during the pull. Not corrected, so this only reports the cost.
for grow in (0, .005, .01, .02, .04):
    depth = scenes['slope']; frames = []
    for k in range(-1, 10):
        z = 1 + grow * (k - 4) / 8
        sy = np.clip(((np.arange(h) - h / 2) / z + h / 2) / 2, 0, h // 2 - 1).round().astype(int) * 2 + np.arange(h) % 2
        sx = np.clip(((np.arange(w) - w / 2) / z + w / 2) / 2, 0, w // 2 - 1).round().astype(int) * 2 + np.arange(w) % 2
        s = np.clip(np.abs(depth - k), 0, 8); lo = np.minimum(s.astype(int), 7)
        img = np.choose(lo, levels[:8])[np.minimum(sy, h - 1)][:, np.minimum(sx, w - 1)]
        frames.append(np.clip(img, 0, top).astype('<u2'))
    out = go(frames); a = out[::2, ::2]; j = np.abs(np.diff(a, axis=1)); ref = np.abs(np.diff(sharp[::2, ::2], axis=1))
    print(f'breathing {grow * 100:.1f}%: detail {detail(out).sum() / detail(sharp).sum():.2f}, steps at cell borders {j[:, 3::8].mean() / j.mean():.2f} (plain scene {ref[:, 3::8].mean() / ref.mean():.2f})')
