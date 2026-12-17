"""Synthetic MLV -> WAV regression tests. Pass the host mlv_dump executable."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave


def mlvi(chunk, count, frames):
    return struct.pack('<4sI8sQHHIHHIIII', b'MLVI', 52, b'v2.0', 42, chunk,
                       count, 1, 0, 1, 0, frames, 25, 1)


def wavi(channels, width=2):
    return struct.pack('<4sIQHHIIHH', b'WAVI', 32, 0, 1, channels, 48000,
                       48000 * width * channels, channels * width, 8 * width)


def audf(n, samples, pad=0, timestamp=None):
    return struct.pack('<4sIQII', b'AUDF', 24 + pad + len(samples),
                       n * 1000 if timestamp is None else timestamp, n, pad) + b'x' * pad + samples


def check(exe, chunks, pcm, channels=1, fail=False, index=False, width=2):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for i, blocks in enumerate(chunks):
            name = 'clip.MLV' if not i else f'clip.M{i-1:02d}'
            count = sum(b.startswith(b'AUDF') for b in blocks)
            (root / name).write_bytes(mlvi(i, len(chunks), count) + b''.join(blocks))
        if index:
            subprocess.run([exe, '-x', 'clip.MLV'], cwd=root, check=True, capture_output=True)
            path = root / 'clip.IDX'
            assert path.exists()
            if index == 'bad_chunk':
                # Keep the final XREF entry intact except for its chunk number.
                idx = bytearray(path.read_bytes())
                assert idx[-9] == 2  # AUDF
                struct.pack_into('<H', idx, len(idx) - 12, 999)
                path.write_bytes(idx)
        result = subprocess.run([exe, '-o', 'test_out.MLV', 'clip.MLV'], cwd=root,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        assert bool(result.returncode) == fail, result.stdout
        path = root / 'test_out.MLV.wav'
        if pcm is None:
            assert not path.exists()
            return
        data = path.read_bytes()
        assert struct.unpack_from('<I', data, 4)[0] == len(data) - 8
        assert struct.unpack_from('<H', data, data.index(b'fmt ') + 20)[0] == width * channels
        with wave.open(str(path), 'rb') as wav:
            assert wav.getparams()[:4] == (channels, width, 48000, len(pcm) // (width * channels))
            assert wav.readframes(wav.getnframes()) == pcm


if __name__ == '__main__':
    exe = Path(sys.argv[1]).resolve()
    h = wavi(1)
    a, b, c = audf(0, b'abcd', 8), audf(1, b'efghijkl'), audf(2, b'mn', 2)
    for blocks in ([h, a, b, c], [h, c, a, b], [b, a, h, c]):
        check(exe, [blocks], b'abcdefghijklmn')
    check(exe, [[h, c, a], [h, b]], b'abcdefghijklmn')
    check(exe, [[h, c, a, b]], b'abcdefghijklmn', index=True)
    check(exe, [[h, a, b, c]], b'abcdefghijkl', fail=True, index='bad_chunk')
    # Frame 1 arrives before frame 0, so finalization must flush pending audio.
    check(exe, [[h, audf(0, b'ab', timestamp=2000), audf(1, b'cd', timestamp=1000),
                 audf(2, b'ef', timestamp=3000)]], b'abcd', fail=True, index='bad_chunk')
    check(exe, [[wavi(2), audf(0, b'ABCD'), audf(1, b'EFGH')]], b'ABCDEFGH', 2)
    check(exe, [[wavi(1, 1), audf(0, b'abc')]], b'abc', width=1)
    check(exe, [[h, audf(0, b'\0\0', timestamp=50000), audf(1, b'ab', timestamp=0)]], b'\0\0ab')
    check(exe, [[h, a, c]], b'abcd', fail=True)
    check(exe, [[h, a, a]], b'abcd', fail=True)
    check(exe, [[a]], None, fail=True)
    check(exe, [[h, a, struct.pack('<4sIQII', b'AUDF', 24, 0, 1, 1)]], b'abcd', fail=True)
    check(exe, [[h, a, struct.pack('<4sIQ', b'AUDF', 16, 0)]], b'abcd', fail=True)
    check(exe, [[h, a, struct.pack('<4sIQ', b'AUDF', 12, 0)]], b'abcd', fail=True)
    check(exe, [[h, a, b[:-1]]], b'abcd', fail=True)
    check(exe, [[h, a], [wavi(2), b]], b'abcd', fail=True)
    check(exe, [[h] + [audf(n, b'ab') for n in reversed(range(140))]], b'ab' * 140)
    print('WAV export passed ordered, reordered, split, indexed, stereo and invalid clips')
