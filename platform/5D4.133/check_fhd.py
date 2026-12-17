"""Check FHD phase and clipping with synthetic or caller-supplied inputs."""
import argparse
import ctypes as c
from pathlib import Path
import struct
import subprocess
import tempfile

import numpy as np


def frames(path, *, numbered=False):
    with path.open('rb') as movie:
        while header := movie.read(8):
            tag, size = struct.unpack('<4sI', header)
            assert size >= 8
            if tag == b'VIDF':
                assert size >= 32
                number, pad = struct.unpack_from('<I8xI', movie.read(24), 8)
                assert pad < size - 32
                movie.seek(pad, 1)
                payload = movie.read(size - 32 - pad)
                assert len(payload) == size - 32 - pad
                yield (number, payload) if numbered else payload
            else:
                movie.seek(size - 8, 1)


def decode(lib, payload, raster=(1920, 1080)):
    handle = c.c_void_p()
    args = [c.c_int() for _ in range(4)]
    error = lib.lj92_open(c.byref(handle), payload, len(payload), *map(c.byref, args))
    if error:
        raise ValueError(f'lj92_open returned {error}')
    try:
        x, y, bits, channels = (arg.value for arg in args)
        width, height = raster
        assert (x*channels, y, bits) == (width, height, 14)
        image = np.empty((height, width), '<u2')
        error = lib.lj92_decode(handle, c.c_void_p(image.ctypes.data), image.size, 0, None, 0)
        if error:
            raise ValueError(f'lj92_decode returned {error}')
        return image
    finally:
        lib.lj92_close(handle)


def phase(image, patches):
    # Coordinates in Bayer cells in a calibration target, before demosaicing.
    def ratio(x, y):
        patch = image[2*y-12:2*y+14, 2*x-12:2*x+14].astype(float) - 2048
        return patch[::2, ::2].mean() / patch[1::2, 1::2].mean()

    blue, neutral, warm = [ratio(x, y) for x, y in patches]
    print('Top-left / bottom-right for blue, neutral and warm patches', blue, neutral, warm)
    assert blue < neutral < warm


def check(data, lib, patches, expected):
    counts = np.zeros(65536, dtype=np.int64)
    sampled = 0
    for i, payload in enumerate(frames(data / 'calibration.MLV')):
        if i in (0, 30):
            image = decode(lib, payload)
            sampled += 1
            if i == 0:
                phase(image, patches)
            counts += np.bincount(image[10:-10, 25:-25].ravel(), minlength=65536)
    print('14-bit counts at 16382 and 16383', counts[16382:16384])
    if sampled != 2 or counts[16384:].any():
        raise ValueError('Expected 14-bit samples in frames 0 and 30')
    clipped = int(counts[16383])

    path = data / 'unpacked.MLV'
    counts.fill(0)
    for payload in frames(path):
        image = np.frombuffer(payload, '<u2').reshape(774, 1824)
        counts += np.bincount(image[10:-10, 25:-25].ravel(), minlength=65536)
    if not counts.any():
        raise ValueError('Missing unpacked samples')
    peak = np.flatnonzero(counts)[-1]
    print('16-bit maximum and occurrences', peak, counts[peak])
    if expected and [clipped, peak, counts[peak]] != expected:
        raise ValueError('Counts differ from the supplied reference')


def synthetic():
    image = np.full((1080, 1920), 4096, dtype='<u2')
    patches = [(32, 32), (64, 32), (96, 32)]
    for (x, y), value in zip(patches, (3072, 4096, 6144)):
        image[2*y-12:2*y+14:2, 2*x-12:2*x+14:2] = value
    phase(image, patches)
    try:
        phase(image, patches[::-1])
    except AssertionError:
        print('Synthetic reversed phase rejected')
    else:
        raise RuntimeError('Reversed phase accepted')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('fixtures', nargs='?', type=Path)
    parser.add_argument('decoder', nargs='?', type=Path,
                        default=Path(__file__).resolve().parents[2] / 'modules/raw_video/mlv_rec/lj92.c')
    parser.add_argument('--patches', type=int, nargs=6, metavar='N',
                        help='blue, neutral and warm Bayer-cell x y pairs')
    parser.add_argument('--expected', type=int, nargs=3, metavar='N',
                        help='clipped sample count, unpacked peak and peak count')
    args = parser.parse_args()
    if not __debug__:
        parser.error('Enable assertions for validation')
    if args.fixtures is None:
        if args.patches or args.expected:
            parser.error('Supply a fixture directory for capture checks')
        synthetic()
    else:
        if not args.patches:
            parser.error('Supply calibration coordinates with --patches')
        points = list(zip(args.patches[::2], args.patches[1::2]))
        if any(not (6 <= x <= 953 and 6 <= y <= 533) for x, y in points):
            parser.error('Calibration patch outside the FHD image')
        with tempfile.TemporaryDirectory() as tmp:
            library = Path(tmp) / 'lj92.so'
            subprocess.run(['cc', '-O3', '-shared', '-fPIC', args.decoder, '-lm', '-o', library], check=True)
            check(args.fixtures / 'data', c.CDLL(str(library)), points, args.expected)
