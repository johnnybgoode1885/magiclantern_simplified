"""Checks motion.py on generated clips. Needs numpy and ffmpeg. python3 tests/motion_check.py"""
import hashlib, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
HERE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE))
import motion

def run(*a):
    subprocess.run([sys.executable, str(HERE/'motion.py'), '--jobs', '4', *map(str, a)], check=True, stdout=subprocess.DEVNULL)

def frames(p, w, h):
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', p, '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], check=True, capture_output=True).stdout
    return np.frombuffer(raw, np.uint8).reshape(-1, h, w, 3)

# grain: rms 1 through a 48 um hole on every film width, so the same film only changes size
def hole(gauge):
    g, w = dict(motion.GAUGE[gauge]), 1200
    pitch = g['width'][0]/1440
    g.update(grain=40, dust=0, soft=0, vignette=0)
    plan = np.zeros((1, 2)), np.ones(1), []
    x = motion.film(np.full((800, w, 3), 128, np.float32), 0, g, plan, pitch, 0, 0)[..., 1]
    r = 24/pitch
    yy, xx = np.mgrid[-int(r)-1:int(r)+2, -int(r)-1:int(r)+2]
    disc = (r+.5-np.hypot(yy, xx)).clip(0, 1)
    n = len(disc)
    v = [(x[i:i+n, j:j+n]*disc).sum()/disc.sum() for i in range(40, 760-n, n) for j in range(40, w-40-n, n)]
    return np.std(v), x[40:760, 40:-40].std()

with ThreadPoolExecutor(3) as pool:
    got = dict(zip(motion.GAUGE, pool.map(hole, motion.GAUGE)))
want = np.interp(128, np.arange(17)*16, [0,32,61,91,116,130,148,152,157,154,146,142,134,126,107,67,0])/100*4
for g, (rms, pixel) in got.items():
    print(f'{g}: rms {rms:.2f} through 48 um, want {want:.2f}. Per pixel {pixel:.1f}')
    assert abs(rms/want-1) < .25

with tempfile.TemporaryDirectory() as t:
    t = Path(t)
    clip = t/'a.mp4'
    subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=s=640x360:r=25:d=2', '-f', 'lavfi', '-i', 'sine=d=2', '-c:v', 'libx264', '-c:a', 'aac', clip], check=True)
    before = hashlib.sha256(clip.read_bytes()).digest()
    for d in 'bcd':
        (t/d).mkdir()
    jobs = [('8mm', clip, '--out', t/'b'), ('16mm', clip, '--out', t/'b', '--color', 'Tri-X'), ('35mm', clip, '--out', t/'b'), ('vhs', clip, '--out', t/'b', '--wear', 10),
            ('vhs', clip, '--out', t/'c', '--wear', 10), ('vhs', clip, '--out', t/'d', '--wear', 10, '--seed', 1)]
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(lambda j: run(*j), jobs))
    assert hashlib.sha256(clip.read_bytes()).digest() == before
    size = {'8mm': (480, 360), '16mm': (640, 360), '35mm': (640, 360), 'vhs': (480, 360)}
    x = {k: frames(t/'b'/f'a-{k}.mp4', *v) for k, v in size.items()}
    for k, v in x.items():
        s = motion.probe(str(t/'b'/f'a-{k}.mp4'))
        assert len(v) == 50 and s[2] == 25 and s[4], (k, len(v), s)
        print(k, '50 frames, 25 fps, sound kept')
    held = sum(np.abs(a.astype(int)-b).mean() < 1.5 for a, b in zip(x['8mm'][1:], x['8mm'][:-1]))
    print('8mm held frames', held)
    assert 12 <= held <= 15                     # 18 of 25 frames a second are new
    gray = np.abs(x['16mm'].astype(int).max(-1)-x['16mm'].min(-1)).mean()
    print(f'Tri-X color spread {gray:.1f}')
    assert gray < 9
    same = (t/'b'/'a-vhs.mp4', t/'c'/'a-vhs.mp4', t/'d'/'a-vhs.mp4')
    a, b, c = (frames(p, 480, 360) for p in same)
    assert (a == b).all() and (a != c).any()
    print('same seed same picture, other seed other picture')
print('OK')
