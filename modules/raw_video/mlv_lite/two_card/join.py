#!/usr/bin/env python3
"""join.py PART... [-o OUT.MLV]: check all files of one two-card take (S*.MLV, .M00, .M01 ...), print one line, optionally write one MLV in frame order."""
import json, struct, sys
import numpy as np
def part(path):
    d = np.memmap(path, 'u1', 'r'); g = lambda o, f: struct.unpack_from('<' + f, d[o:o + struct.calcsize('<' + f)].tobytes())
    magic, size, _, guid, num, count, flags = g(0, '4sI8sQHHI'); frames = g(36, 'I')[0]; ext = str(path)[-3:].upper(); assert (magic, size, count) == (b'MLVI', 52, 0) and num == (0 if ext == 'MLV' else int(ext[1:]) + 1), (path, magic, size, num, count)
    x, seen, vid = 0, [], []
    while x < len(d):
        t, n = g(x, '4sI'); assert n >= 16 and x + n <= len(d), (path, x, t, n); seen.append(t.decode())
        if t == b'RAWI': w, h = g(x + 16, 'HH')
        if t == b'VIDF':
            if len(vid) == frames: break                       # a write that failed half way
            ts, k = g(x + 8, 'QI'); assert g(x + 20, '4HI') == (0, 0, 0, 0, 32); vid.append((k, ts, x, n, num))
        x += n
    assert seen[:7] == ['MLVI', 'RAWI', 'IDNT', 'EXPO', 'WBAL', 'NULL', 'VIDF'][:len(seen[:7])] and len(vid) == frames, (seen[:8], len(vid), frames)
    return d, guid, num, vid, (w, h)
def join(paths, out=None):
    p = sorted((part(x) for x in paths), key=lambda q: q[2]); assert [q[2] for q in p] == list(range(len(p))), ('missing or double file', [q[2] for q in p])
    assert len({q[1] for q in p}) == len({q[4] for q in p}) == 1, 'files of different takes'
    vid = sorted(v for q in p for v in q[3]); ks = [v[0] for v in vid]; assert len(set(ks)) == len(ks), 'a frame is there twice'
    gap = np.diff([v[1] for v in vid]) if len(vid) > 1 else np.array([0]); d = [q[0] for q in p]
    r = dict(size=list(p[0][4]), frames=len(vid), files=[len(q[3]) for q in p], missing=sorted(set(range(ks[-1] + 1)) - set(ks)) if ks else [], gap_us=[int(gap.min()), int(gap.max())])
    if out:
        head = bytearray(d[0][:4096].tobytes()); struct.pack_into('<HH', head, 24, 0, 1); struct.pack_into('<I', head, 28, 0); struct.pack_into('<I', head, 36, len(vid))
        with open(out, 'xb') as f:
            f.write(head)
            for k, ts, x, n, c in vid: f.write(d[c][x:x + n])
    return r, vid, d
if __name__ == '__main__':
    a = sys.argv[1:]; o = a.pop(a.index('-o') + 1) if '-o' in a else None; print(json.dumps(join([x for x in a if x != '-o'], o)[0]))
