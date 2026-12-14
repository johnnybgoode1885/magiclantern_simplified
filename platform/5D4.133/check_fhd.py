"""Reproduce the FHD phase and clipping checks on the archived camera captures."""
import ctypes as c
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

import numpy as np


def frames(path):
    with path.open('rb') as movie:
        while header := movie.read(8):
            tag, size = struct.unpack('<4sI', header)
            assert size >= 8
            if tag == b'VIDF':
                assert size >= 32
                pad = struct.unpack_from('<I', movie.read(24), 20)[0]
                assert pad < size - 32
                movie.seek(pad, 1)
                payload = movie.read(size - 32 - pad)
                assert len(payload) == size - 32 - pad
                yield payload
            else:
                movie.seek(size - 8, 1)


def decode(lib, payload):
    handle = c.c_void_p()
    args = [c.c_int() for _ in range(4)]
    error = lib.lj92_open(c.byref(handle), payload, len(payload), *map(c.byref, args))
    if error:
        raise ValueError(f'lj92_open returned {error}')
    try:
        x, y, bits, channels = (arg.value for arg in args)
        assert x*y*channels == 1920*1080 and bits == 14
        image = np.empty((1080, 1920), '<u2')
        error = lib.lj92_decode(handle, c.c_void_p(image.ctypes.data), image.size, 0, None, 0)
        if error:
            raise ValueError(f'lj92_decode returned {error}')
        return image
    finally:
        lib.lj92_close(handle)


def phase(image):
    # Coordinates in Bayer cells on the recorded desktop, before demosaicing.
    def ratio(x, y):
        patch = image[2*y-12:2*y+14, 2*x-12:2*x+14].astype(float) - 2048
        return patch[::2, ::2].mean() / patch[1::2, 1::2].mean()

    blue, neutral, warm = ratio(137, 242), ratio(139, 286), ratio(236, 286)
    print('Top-left / bottom-right for blue, neutral and warm patches', blue, neutral, warm)
    assert blue < neutral < warm


def check(data, lib):
    counts = np.zeros(65536, dtype=np.int64)
    for i, payload in enumerate(frames(data / 'calibration.MLV')):
        if i in (0, 30):
            image = decode(lib, payload)
            if i == 0:
                phase(image)
            counts += np.bincount(image[10:-10, 25:-25].ravel(), minlength=65536)
    print('14-bit counts at 16382 and 16383', counts[16382:16384])
    assert counts[16383] == 645922 and not counts[16384:].any()

    path = data / 'unpacked.MLV'
    counts.fill(0)
    for payload in frames(path):
        image = np.frombuffer(payload, '<u2').reshape(774, 1824)
        counts += np.bincount(image[10:-10, 25:-25].ravel(), minlength=65536)
    peak = np.flatnonzero(counts)[-1]
    print('16-bit maximum and occurrences', peak, counts[peak])
    assert peak == 15272 and counts[peak] == 1


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        library = Path(tmp) / 'lj92.so'
        subprocess.run(['cc', '-O3', '-shared', '-fPIC', sys.argv[2], '-lm', '-o', library], check=True)
        check(Path(sys.argv[1]) / 'data', c.CDLL(str(library)))
