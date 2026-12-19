#!/usr/bin/env python3
"""Plan compressed (LJ92) 4K RAW on the 5D4 from measured 1080p jobs.

The 1080p LJ92 recorder logs one LJJOB row per encoder job in RAW4K.LOG.
This tool turns those rows into a per-core encoder pixel rate and an output
size in bytes per pixel, then checks candidate 4K modes against three
limits:

* encoder time per band must fit the usable window between Canon's
  per-frame writes (about 38 ms at 25p, see fhd_lj.h),
* the compressed stream must fit the card's sustained write rate,
* any deficit must fit the RAM buffer for the planned take length.

Without a log it uses --mpxs and --bpp. Numbers are estimates until the
4K bands are measured on the camera.

    python3 tools/5d4_lj4k_plan.py --log RAW4K.LOG --card-mbps 120
    python3 tools/5d4_lj4k_plan.py --mpxs 131 --bpp 1.0 --cores 2 --card-mbps 120
"""
import argparse
import json
import math
import re
import statistics
import sys

FHD_PIXELS = 2248 * 1265          # LJ_GEOM_REC, the 1080p LJ92 input

# LJJOB frame attempt depth set ready accepted gate launch phase kick_age
#       wait stop error huff bytes changed  + 9 source samples
LJJOB = re.compile(r'^LJJOB ((?:-?[0-9a-fA-F]+ ){15}-?\d+)')


def calibrate(text, pixels=FHD_PIXELS):
    """Median encoder rate (Mpx/s, one core) and output bytes/pixel."""
    times, sizes = [], []
    for line in text.splitlines():
        m = LJJOB.match(line)
        if not m:
            continue
        f = m.group(1).split()
        ready, error, size = int(f[4]), int(f[12], 16), int(f[14])
        if error or size <= 0:
            continue
        sizes.append(size / pixels)
        if ready > 0:
            times.append(ready)
    if not times or not sizes:
        raise ValueError('no usable LJJOB rows (need ready > 0, error 0, bytes > 0)')
    us = statistics.median(times)
    return {'jobs': len(times), 'median_ready_us': us,
            'mpxs_per_core': round(pixels / us, 1),
            'bytes_per_pixel': round(statistics.median(sizes), 3)}


def plan(width, height, fps, mpxs, cores, bpp, window_ms, card_mbps,
         buffer_mb, take_s, whole_frames=False):
    """Bands: every core encodes 1/cores of each frame inside the window.
    Whole frames: cores take alternate frames, as Canon's 4K MJPEG does
    on JPEG cores 0 and 1, so each job may last cores frame periods. A job
    still dies if it crosses Canon's per-frame D0082408 write, so whole
    frames only help if that write does not stop the core in use."""
    px = width * height
    frame_ms = 1e3 / fps
    if whole_frames:
        band_ms = px / (mpxs * 1e6) * 1e3
        limit = cores * frame_ms
    else:
        band_ms = px / cores / (mpxs * 1e6) * 1e3
        limit = min(window_ms, frame_ms)
    stream = px * bpp * fps / 1e6
    row = {'mode': f'{width}x{height}@{fps:g}', 'cores': cores,
           'split': 'whole frames' if whole_frames else 'bands',
           'job_ms': round(band_ms, 1), 'limit_ms': round(limit, 1),
           'encoder_ok': band_ms <= limit,
           'stream_MBps': round(stream, 1)}
    # Tallest frame the encoder allows at this width.
    per_job = limit / 1e3 * mpxs * 1e6 * (1 if whole_frames else cores)
    row['max_rows_encoder'] = int(per_job / width) & ~1
    if card_mbps:
        deficit = stream - card_mbps
        row['card_MBps'] = card_mbps
        row['card_ok'] = deficit <= 0
        row['buffer_s'] = math.inf if deficit <= 0 else round(buffer_mb / deficit, 1)
        row['take_ok'] = deficit <= 0 or row['buffer_s'] >= take_s
        row['max_rows_card'] = int(card_mbps * 1e6 / (width * bpp * fps)) & ~1
    return row


def scenarios(args):
    modes = [(4104, 2166), (4096, 2160), (4104, 1716), (3840, 1600)]
    if args.mode:
        modes = [tuple(int(v) for v in m.lower().split('x')) for m in args.mode]
    for w, h in dict.fromkeys(modes):
        for fps in args.fps:
            for c in args.cores:
                yield plan(w, h, fps, args.mpxs, c, args.bpp, args.window_ms,
                           args.card_mbps, args.buffer_mb, args.take_s,
                           args.whole_frames)


def selftest():
    # Two synthetic 1080p jobs: 21700 us and 21900 us, 2.84 MB each.
    rows = ['LJJOB 1 0 2 abcd 21700 21800 0 5 0 3 900 40 0 0 2843720 0 1 2 3 4 5 6 7 8 9',
            'LJJOB 2 0 2 abce 21900 22000 0 5 0 3 900 40 0 0 2843720 0 1 2 3 4 5 6 7 8 9',
            'LJJOB 3 1 2 abcf 21000 0 0 5 0 3 900 40 1f 0 0 1 1 2 3 4 5 6 7 8 9']
    c = calibrate('\n'.join(rows))
    assert c['jobs'] == 2 and abs(c['mpxs_per_core'] - 130.4) < 0.5, c
    assert c['bytes_per_pixel'] == 1.0, c
    r = plan(4104, 2166, 25, 131, 1, 1.0, 38, 120, 1024, 60)
    assert not r['encoder_ok'] and round(r['job_ms']) == 68, r
    r = plan(4104, 2166, 25, 131, 2, 1.0, 38, 120, 1024, 60)
    assert r['encoder_ok'] and round(r['job_ms']) == 34, r
    w = plan(4104, 2166, 25, 131, 2, 1.0, 38, 120, 1024, 60, True)
    assert w['encoder_ok'] and round(w['job_ms']) == 68 and w['limit_ms'] == 80, w
    assert not r['card_ok'] and r['max_rows_card'] == 1168, r
    r = plan(4104, 1168, 25, 131, 2, 1.0, 38, 120, 1024, 60)
    assert r['card_ok'] and r['take_ok'], r
    print('selftest ok')


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--log', help='RAW4K.LOG with LJJOB rows from a 1080p LJ92 take')
    p.add_argument('--mpxs', type=float, default=131.0,
                   help='encoder Mpx/s per core (default: 1080p measurement, 131)')
    p.add_argument('--bpp', type=float, default=1.0, help='compressed bytes per pixel')
    p.add_argument('--cores', type=int, nargs='+', default=[1, 2, 3])
    p.add_argument('--fps', type=float, nargs='+', default=[23.976, 25.0])
    p.add_argument('--mode', nargs='+', help='WxH, e.g. 4104x2166')
    p.add_argument('--window-ms', type=float, default=38.0)
    p.add_argument('--whole-frames', action='store_true',
                   help='cores take alternate whole frames instead of bands')
    p.add_argument('--card-mbps', type=float, help='measured sustained card write MB/s')
    p.add_argument('--buffer-mb', type=float, default=1024.0)
    p.add_argument('--take-s', type=float, default=60.0)
    p.add_argument('--selftest', action='store_true')
    a = p.parse_args(argv)
    if a.selftest:
        selftest()
        return 0
    out = {}
    if a.log:
        with open(a.log, errors='replace') as f:
            out['calibration'] = calibrate(f.read())
        a.mpxs = out['calibration']['mpxs_per_core']
        a.bpp = out['calibration']['bytes_per_pixel']
    out['assumed'] = {'mpxs_per_core': a.mpxs, 'bytes_per_pixel': a.bpp}
    out['plans'] = list(scenarios(a))
    print(json.dumps(out, indent=2, default=str))
    return 0


if __name__ == '__main__':
    sys.exit(main())
