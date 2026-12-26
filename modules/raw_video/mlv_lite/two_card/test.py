"""Host test of the recorder behind the record button. test.py [CASE...]. The model builds every pixel from frame, column and row, so a frame cut too early, moved or mixed is seen.
Every case is one take with a fault, then two whole takes, or a refusal when memory is still in use."""
import contextlib, json, os, re, struct, subprocess as sp, sys, tempfile, runpy
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
k = Path(__file__).resolve().parent; D = 72; ROW = 4336 + 2*D; W, H = 2304, 1296; LX, LY = (144 + (4104 + 2*D - W)//2)//128*128, (46 + (2168 - H)//2)//2*2
join = runpy.run_path(str(k/'join.py'))['join']
import argparse
args = argparse.ArgumentParser(description=__doc__)
for flag in ('cmos', 'lists', 'rom', 'ram'):
    args.add_argument('--' + flag, type=Path, required=True)
args.add_argument('cases', nargs='*', type=int)
fixture = args.parse_args()
s = fixture.cmos.read_text(errors='replace').split('BLK cmos10022')[1].split('END cmos10022')[0]
arch = b''.join(struct.pack('<I', int(w, 16)) for l in s.splitlines() if re.match('^[0-9A-F]{8}: ', l) for w in l.split()[1:])[:0x37dc]
live = json.loads(fixture.lists.read_text())
blob = bytearray(arch); blob[0xb24:0xb24 + 452] = struct.pack('<113I', *live[:113]); blob[0x1e8c:0x1e8c + 1764] = struct.pack('<441I', *live[113:554])
R = [0, 1, H//2, H - 2, H - 1]; X, Y = np.meshgrid(np.arange(LX, LX + W, dtype=np.uint32), np.array(R, np.uint32) + LY)
def px(s):
    a = (X + ROW*Y + np.uint32(s*9600000 & 0xffffffff)).astype(np.uint32)*np.uint32(2654435761); a ^= a >> np.uint32(15); a *= np.uint32(2246822519); return (a ^ a >> np.uint32(13)) & 0x3fff
def serial(d, x0, guess):
    f = d[x0 + 64:x0 + 64 + W*14//8*H].reshape(H, -1)[R]; b = np.unpackbits(f.reshape(-1, 2)[:, ::-1].reshape(-1)).reshape(-1, 14); got = (b @ (1 << np.arange(13, -1, -1))).reshape(len(R), W)
    for n in ([guess] if guess else []) + list(range(1, 600)):
        if np.array_equal(got, px(n)): return n
    raise AssertionError('picture of no frame')
def case(arg):
    t, (fault, status, pinned, second) = arg; o = t/str(fault); o.mkdir()
    p = sp.run([t/'m', str(fault), t/'blob', fixture.rom, fixture.ram], stdout=sp.PIPE, stderr=sp.PIPE, text=True, env={**os.environ, 'CLIP_OUT': str(o/'clip')}, timeout=280)
    assert not p.returncode, (p.returncode, p.stdout, p.stderr[-600:])
    want = set(); out = p.stdout.splitlines(); line = [f'fault {fault}:']
    for i, l in enumerate(out):
        m = re.match(r'take (\d) status (\d+) asked (\d+) lost (\d+) cf (\d+) sd (\d+) parts (\d+) name (S\d+)\.MLV pinned (\d) notice (.*)', l)
        if not m: assert i == 1 and second == 'refused' and 'refused: 4K RAW: restart' in l, l; line.append('then refused'); continue
        _, st, asked, lost, cf, sd, parts, name, pin, note = m.groups(); st, asked, lost, cf, sd, parts, pin = map(int, (st, asked, lost, cf, sd, parts, pin))
        assert (st, pin) == ((status, pinned) if i == 0 else (65, 0) if i == 1 else (0, 0)), (l, p.stderr[-300:])
        line.append(f'{st}/{cf}+{sd}' + (f' lost {lost}' if lost else '') + f' in {parts}')
        files = sorted(o.glob(f'clip.{name}.*'))
        if st in (0, 66, 67, 68, 101):
            j, vid, d = join(files); ser = []
            for q in vid: ser.append(serial(d[q[4]], q[2], ser and ser[-1] + q[0] - vid[len(ser) - 1][0]))
            assert all(b - a == q[0] - r[0] for a, b, r, q in zip(ser, ser[1:], vid, vid[1:])), 'wrong frame'
            assert j['frames'] == cf + sd and (asked - lost == cf + sd or st == 66 and fault == 42) and len(files) == parts, (j, l)
            assert st or asked >= 40, l
            assert i or fault in LOSES or not lost, l
            assert not i or not lost, l
            want |= set(files)
        elif fault == 45 and i == 0: want |= set(files)
    assert len(out) == (2 if second == 'refused' else 3), out
    assert set(o.glob('clip.*')) == want, 'files left over'
    return ' '.join(line)
# status of the first take, pinned, what comes next. Canon state: 1 no frames, 2 no RAW, 4 other mode, 5 no memory, 6 dead after, 8 9 11 12 17 18 odd tables, 10 other start order, 13 14 other timing, 21 22 no photo memory
# cards: 23 no SD file, 24 SD fails, 41 CF fails, 42 both fail, 43 no CF, 44 SD full, 45 SD hangs, 46 slow cards, 47 3 s stalls, 52 no second file on a card, 53 CF fills up. 40 a frame is never written, 48 one DMA channel, 49 none, 50 one DMA error, 51 slow DMA
# 60 mode dial turned, 61 Live View taken away, 63 and given back after 0.8 s, 62 magnified, all in the middle of the take
LOSES = (24, 40, 41, 42, 46, 47, 48, 50, 51, 52, 53)
cases = ((0, 0, 0, ''), (1, 35, 1, 'refused'), (2, 4, 0, ''), (4, 26, 0, ''), (5, 25, 0, ''), (6, 101, 1, 'refused'), (8, 26, 0, ''), (9, 32, 0, ''), (10, 0, 0, ''), (11, 35, 1, 'refused'), (12, 35, 1, 'refused'), (13, 46, 0, ''), (14, 41, 0, ''),
         (17, 34, 0, ''), (18, 34, 0, ''), (21, 52, 0, ''), (22, 52, 0, ''), (23, 63, 0, ''), (24, 66, 0, ''), (40, 0, 0, ''), (41, 66, 0, ''), (42, 66, 0, ''), (43, 62, 0, ''), (44, 63, 0, ''), (45, 61, 0, 'refused'), (46, 0, 0, ''), (47, 0, 0, ''),
         (48, 0, 0, ''), (49, 65, 0, ''), (50, 0, 0, ''), (51, 0, 0, ''), (52, 67, 0, ''), (53, 67, 0, ''), (60, 68, 1, 'refused'), (61, 68, 1, 'refused'), (62, 68, 1, 'refused'), (63, 68, 0, ''))
if fixture.cases: cases = tuple(c for c in cases if c[0] in fixture.cases)
if not cases: args.error('No matching test case')
with tempfile.TemporaryDirectory(dir=os.environ.get('TMP_DIR')) as t:
    t = Path(t); (t/'blob').write_bytes(blob)
    sp.run(['gcc', f'-DWIDE_D={D}', '-DAFP=10', '-DSPARE=188', '-DAFW=0', '-DRX=(0)', '-DLIVE', '-DLCELLS=20', '-DLMAX=64', '-DSPLIT_PART=(80ull<<20)', '-DCARD_MIN=(40ull<<20)', '-O2', '-no-pie', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-format', '-Wno-misleading-indentation', '-Wno-int-to-pointer-cast', '-Wno-pointer-to-int-cast', '-I', k, k/'mock.c', '-o', t/'m'], check=True)
    def safe(a):
        try: return case(a), 0
        except Exception as e: return f'fault {a[1][0]} FAILED {type(e).__name__} {str(e)[:900]}', 1
        finally:
            for f in (t/str(a[1][0])).glob('clip*'): f.unlink()
    with ThreadPoolExecutor(int(os.environ.get('JOBS', 6))) as ex: res = list(ex.map(safe, [(t, c) for c in cases]))
print(*(r[0] for r in res), sep='\n'); print(len(res) - sum(r[1] for r in res), 'of', len(res), 'cases as expected'); sys.exit(any(r[1] for r in res))
