"""Synthetic MLV VIDF bounds tests. Pass the host mlv_dump executable."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def mlvi(frames):
    return struct.pack('<4sI8sQHHIHHIIII', b'MLVI', 52, b'v2.0', 42, 0, 1, 0,
                       1, 0, frames, 0, 25000, 1000)


def rawi(width, height, bpp=12):
    info = bytearray(160)
    pitch = width * bpp // 8
    struct.pack_into('<IIiiiii', info, 0, 1, 0, height, width, pitch, pitch * height, bpp)
    struct.pack_into('<ii', info, 28, 512, (1 << bpp) - 1)
    return struct.pack('<4sIQHH', b'RAWI', 180, 0, width, height) + bytes(info)


def vidf(number, payload, size=None, space=0):
    size = 32 + space + len(payload) if size is None else size
    return struct.pack('<4sIQIHHHHI', b'VIDF', size, number * 40000, number,
                       0, 0, 0, 0, space) + b'\0' * space + payload


def run(exe, blocks, frames):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / 'clip.MLV').write_bytes(mlvi(frames) + b''.join(blocks))
        result = subprocess.run([exe, '-o', 'out.MLV', 'clip.MLV'], cwd=root,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = root / 'out.MLV'
        data = out.read_bytes() if out.exists() else b''
        return result, data.count(b'VIDF')


if __name__ == '__main__':
    exe = Path(sys.argv[1]).resolve()
    width, height = 4104, 2166          # 5D4 4K RAW12: 13.3 MB, above the 8 MiB block buffer
    frame = width * height * 12 // 8
    good = vidf(0, bytes(frame))
    # A block that claims 64 bytes: the reader must not copy a whole RAWI frame from it.
    short = vidf(1, b'', size=64, space=32)
    # Header and frameSpace exceed the block.
    tiny = struct.pack('<4sI', b'VIDF', 24) + b'\0' * 16
    for blocks, saved in (([good], 1), ([good, short], 1), ([short, good], 1),
                          ([tiny, good], 1), ([good, vidf(1, bytes(frame), space=64)], 2)):
        result, count = run(exe, [rawi(width, height)] + blocks, len(blocks))
        assert result.returncode >= 0, result.stdout[-400:]
        assert count == saved, (count, saved, result.stdout[-400:])
    # No RAWI before the first frame.
    result, count = run(exe, [vidf(0, bytes(64)), rawi(16, 4), vidf(1, bytes(96))], 2)
    assert result.returncode >= 0 and count == 1, result.stdout[-400:]
    print('VIDF bounds: short, tiny, padded and pre-RAWI blocks passed')
