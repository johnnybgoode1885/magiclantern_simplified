#!/usr/bin/env python3
"""Checks long exposures of real clips against LibRaw's decoder. Needs numpy and rawpy.
check.py HOST HOST_SANITIZED FRAMES WORKDIR CLIP..."""
import io, os, pathlib, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
import numpy as np, rawpy
host, san, framer, work = sys.argv[1:5]; work = pathlib.Path(work); work.mkdir(parents=True, exist_ok=True)

def blocks(d):
    at = 0
    while at + 16 <= len(d):
        n = struct.unpack_from('<I', d, at + 4)[0]
        if n < 16 or at + n > len(d): break
        yield d[at:at+4], at, n
        at += n

def libraw(jpeg, w, h):
    tags = [(254,4,1,0),(256,4,1,w),(257,4,1,h),(258,3,1,16),(259,3,1,7),(262,3,1,32803),(271,2,6,300),(272,2,6,300),
            (273,4,1,512),(277,3,1,1),(278,4,1,h),(279,4,1,len(jpeg)),(33421,3,2,0x20002),(33422,1,4,0x01000201),
            (50706,1,4,0x401),(50714,4,1,0),(50717,4,1,65535)]
    b = bytearray(b'II*\0\x08\0\0\0' + struct.pack('<H', len(tags)) + b''.join(struct.pack('<HHII', *t) for t in tags) + bytes(4)).ljust(512, b'\0')
    b[300:306] = b'Canon\0'
    with rawpy.imread(io.BytesIO(bytes(b) + jpeg)) as r: return r.raw_image.copy()

def clip(path):
    d = np.memmap(path, 'u1', 'r'); d = d.tobytes(); w, h, out, bits = 0, 0, [], 0
    for t, at, n in blocks(d):
        if t == b'RAWI': w, h = struct.unpack_from('<HH', d, at + 16); bits = struct.unpack_from('<I', d, at + 52)[0].bit_length()
        if t == b'VIDF': out.append((at + 32 + struct.unpack_from('<I', d, at + 28)[0], at + n))
    return d, w, h, bits, out

def run(exe, mode, path, out, start=0, length=0, **env):
    r = subprocess.run([exe, str(mode), str(start), str(length), str(path), str(out)], capture_output=True, text=True, env={**os.environ, **env})
    return r.returncode, (r.stdout + r.stderr).strip()

def picture(p, w, h): return np.frombuffer(pathlib.Path(p).read_bytes()[1024:], '<u2').reshape(h, w)

for path in sys.argv[5:]:
    d, w, h, bits, at = clip(path); shift = 16 - bits
    with ThreadPoolExecutor(8) as pool: frames = np.stack(list(pool.map(lambda a: libraw(d[a[0]:a[1]], w, h), at)))
    s = frames.sum(0, dtype=np.uint64); n = len(frames)
    mean = ((s << np.uint64(shift)) + np.uint64(n // 2)) // np.uint64(n)
    peak = frames.max(0).astype(np.uint32) << shift
    c, text = run(host, 0, path, work / 'nd.dng'); assert c == 0, text
    nd = picture(work / 'nd.dng', w, h); assert (nd == mean).all(), ('smooth differs', np.abs(nd.astype(int) - mean.astype(int)).max())
    c, text = run(host, 1, path, work / 'tr.dng'); assert c == 0, text
    tr = picture(work / 'tr.dng', w, h); assert ((tr >= mean) & (tr <= np.maximum(peak, mean))).all()
    print(f'{path}: {n} frames, {w}x{h} {bits}-bit, smooth equals LibRaw mean exactly; trails between mean and peak, '
          f'{100 * (tr > mean).mean():.2f}% of pixels lifted; {text.split(", ")[-1]}')
    with rawpy.imread(str(work / 'nd.dng')) as r: assert r.raw_image.shape == (h, w) and r.color_desc == b'RGBG' and (r.raw_image == nd).all()
    # Moving light on the real background, and the same frames without it
    if path == sys.argv[5]:
        lit = frames.copy(); white = (1 << bits) - 1; span = w - 200
        for i in range(n):
            x0 = 100 + int(span * i / n); x1 = 100 + int(span * (i + 1) / n) + 2
            lit[i, 300:308, x0:x1] = np.minimum(lit[i, 300:308, x0:x1] + int(.6 * white), white)
        def merge(f, m): return np.frombuffer(subprocess.run([framer, str(m), str(bits), str(w), str(h)], input=f.tobytes(), stdout=-1, check=True).stdout, '<u2').reshape(h, w)
        plain, trail, smooth = merge(frames, 1), merge(lit, 1), merge(lit, 0)
        assert (plain == tr).all()
        want = (np.minimum(frames.max(0)[300:308, 110:w-110] + int(.6 * white), white)).astype(int) << shift
        got = trail[300:308, 110:w-110].astype(int); print('  injected light: trail brightness', f'{(got / want).min():.3f} to {(got / want).max():.3f} of the light itself; smooth keeps {np.median(smooth[300:308,110:w-110] / want):.2f}')
        assert (got > .9 * want).all()
        out = np.ones((h, w), bool); out[298:310, 98:w-90] = False
        print('  pixels changed away from the light:', int((trail != plain)[out].sum())); assert (trail != plain)[out].mean() < 1e-3
        np.save(work / 'trail.npy', trail)
        # Short part of the clip, split files, faults
        c, text = run(host, 0, path, work / 'part.dng', 1000, 1000); assert c == 0 and 24 <= int(text.split()[2]) <= 26, text; print('  second 1 to 2:', text)
        cut = [(k, a, m) for k, a, m in blocks(d) if k == b'VIDF']; half = len(cut) // 2; small = cut[:12]
        base = d[:cut[0][1]]
        def file(name, frs, num, count):
            b = bytearray(base) + b''.join(d[a:a+m] for _, a, m in frs)
            struct.pack_into('<HH', b, 24, num, count); struct.pack_into('<I', b, 36, len(frs)); (work / name).write_bytes(b)
        file('one.MLV', small, 0, 1); file('two.MLV', small[:7], 0, 2); file('two.M00', small[7:], 1, 2)
        assert run(san, 1, work / 'one.MLV', work / 'one.dng')[0] == 0
        c, text = run(san, 1, work / 'two.MLV', work / 'two.dng'); assert c == 0, text
        assert (work / 'one.dng').read_bytes() == (work / 'two.dng').read_bytes()
        bad = {}
        def refuse(label, mode, src, **env):
            (work / 'bad.dng').unlink(missing_ok=True); c, text = run(san, mode, src, work / 'bad.dng', **env)
            assert c == 1 and 'REFUSED' in text and not (work / 'bad.dng').exists(), (label, c, text); bad[label] = text.split(', ')[-1]
        (work / 'two.M00').unlink(); refuse('missing part', 1, work / 'two.MLV')
        one = (work / 'one.MLV').read_bytes()
        (work / 'x.MLV').write_bytes(one[:len(one) - 1000]); refuse('truncated', 0, work / 'x.MLV')
        q = bytearray(one); q[len(base) + 2000000] ^= 0x55; (work / 'x.MLV').write_bytes(q); c, text = run(san, 0, work / 'x.MLV', work / 'bad.dng'); print('  flipped byte:', text.split(', ')[-1] if c else 'decoded to a wrong value, not detectable')
        # Row count varies between clips. Exercise every actual allocation.
        c, msg = run(san, 1, work / 'one.MLV', work / 'probe.dng', COUNT_ALLOC='1')
        assert c == 0 and 'allocations ' in msg, msg
        for i in range(int(msg.split('allocations ')[1].split()[0])): refuse(f'no memory {i}', 1, work / 'one.MLV', DENY=str(i))
        refuse('cancel', 1, work / 'one.MLV', STOP='30'); refuse('card full', 0, work / 'one.MLV', FULL='1500000')
        print('  refused cleanly, no file left:', bad)
