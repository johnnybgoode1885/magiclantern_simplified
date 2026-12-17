#!/usr/bin/env python3
"""70D deflicker-style XMP corrections from linear PGM or camera RAW files."""
import argparse
import math
from pathlib import Path
from statistics import median
from dpraw_hdr import read_pgm


def measure(path, percentile, black, white):
    if path.suffix.lower() == '.pgm':
        w, h, pixels = read_pgm(path)
        samples = pixels[::max(1, len(pixels)//250000 | 1)]
    else:
        import rawpy
        with rawpy.imread(str(path)) as raw:
            height, width = raw.raw_image_visible.shape
            samples = raw.raw_image_visible[::11, ::11].ravel().tolist()
            if black is None:
                black = median(raw.black_level_per_channel)
            if white is None:
                white = raw.white_level
    black = 0 if black is None else black
    white = 65535 if white is None else white
    if not samples or not 0 <= black < white <= 65535:
        raise ValueError(f'Invalid RAW range for {path}')
    level = sorted(samples)[round((len(samples)-1)*percentile/100)]
    if not black < level < white:
        raise ValueError(f'Percentile at black or clipped in {path}')
    return math.log2((level-black)/(white-black))


def run(paths, percentile, black, white, window, write):
    if not 0 < percentile < 100 or window < 0:
        raise ValueError('Use a percentile between 0 and 100 and nonnegative radius')
    dest = [p.with_suffix('.xmp') for p in paths]
    if len({p.resolve() for p in dest}) != len(paths) or any(p.suffix.lower()=='.xmp' for p in paths):
        raise ValueError('Conflicting sidecar paths')
    if write:
        for p in dest:
            if any(x.name.casefold()==p.name.casefold() for x in p.parent.iterdir()):
                raise FileExistsError(p)
    levels = [measure(p, percentile, black, white) for p in paths]
    target = median(levels)
    for i, (p, level) in enumerate(zip(dest, levels)):
        ref = median(levels[max(0,i-window):i+window+1]) if window else target
        delta = min(6, max(-6, ref-level))
        print(f'{delta:+.5f} EV  {p}')
        if write:
            with p.open('x') as out:
                out.write(f'''<x:xmpmeta xmlns:x="adobe:ns:meta/">
<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
<rdf:Description rdf:about="" xmlns:crs="http://ns.adobe.com/camera-raw-settings/1.0/"
 crs:ProcessVersion="11.0" crs:Exposure2012="{delta:+.5f}" crs:HasSettings="True"/>
</rdf:RDF></x:xmpmeta>
''')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('frames', nargs='+', type=Path)
    p.add_argument('--percentile', type=float, default=50)
    p.add_argument('--black', type=int)
    p.add_argument('--white', type=int)
    p.add_argument('--radius', type=int, default=0, help='Local median radius, zero for whole sequence')
    p.add_argument('--write', action='store_true', help='Create missing sidecars')
    a = p.parse_args()
    try:
        run(a.frames, a.percentile, a.black, a.white, a.radius, a.write)
    except (OSError, ValueError, ImportError, RuntimeError) as exc:
        p.error(str(exc))
