"""Offline split-band experiments. Requires Pillow, a C compiler and libjpeg."""
from fractions import Fraction
from io import BytesIO
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from PIL import Image

ROOT = Path(__file__).resolve().parents[3]


def payload(seq, factor, scan):
    # libjpeg expects natural order. Only the first 14 zigzag entries vary.
    low = [19] * 64
    for index, value in zip((0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11),
                            (17, 18, 18, 24, 21, 24, 47, 26, 26, 47, 99, 66, 56, 66)):
        low[index] = (value*19+50)//100
    image = Image.new('YCbCr', (32, 24 if seq % 2 else 16), (2 + 4 * seq, 128, 128))
    buf = BytesIO()
    image.save(buf, 'JPEG', subsampling=1, qtables=[[1] * 64, [factor * x for x in low]])
    data = buf.getvalue()
    if scan:
        pos = data.index(b'\xff\xda') + 2
        return data[pos + int.from_bytes(data[pos:pos+2], 'big'):-2]
    return data


def recover(folder, decoder, paths, expected, issue=None):
    cmd = [sys.executable, ROOT / 'tools/5d4_wide_recover.py', '--decoder', decoder,
           '--out', folder, *paths]
    result = subprocess.run(cmd, stdout=subprocess.PIPE)
    assert result.returncode == int(issue is not None), result.stdout
    report = json.loads((folder / 'report.json').read_text())
    assert [frame['frame'] for frame in report['frames']] == expected
    if issue:
        assert any(issue in row for row in report['issues']), report
    else:
        assert not report['issues']
    for frame in report['frames']:
        i = 2 * frame['frame']
        expected_bytes = bytes([128, i]) * (32 * 16) + bytes([128, i+1]) * (32 * 24)
        assert (folder / frame['file']).read_bytes() == expected_bytes


def packets(work):
    writer, decoder = work / 'writer', work / 'decoder'
    subprocess.run(['cc', '-O2', Path(__file__).with_suffix('.c'), '-o', writer], check=True)
    subprocess.run(['cc', '-O2', ROOT / 'tools/5d4_wide_decode.c',
                    '-ljpeg', '-lm', '-o', decoder], check=True)
    paths = [work / str(i) for i in range(4)]
    for factor in range(1, 5):
        for scan in (0, 1):
            for i, path in enumerate(paths):
                data = subprocess.check_output([writer, str(i), str(factor), str(scan)],
                                               input=payload(i, factor, scan))
                path.write_bytes(data)
            recover(work / f'pair-{factor}-{scan}', decoder,
                    [paths[i] for i in (3, 0, 2, 1)], [0, 1])
    recover(work / 'duplicate', decoder, paths + [paths[2]], [0], 'duplicate')
    damaged = bytearray(paths[2].read_bytes())
    damaged[4096] ^= 1
    paths[2].write_bytes(damaged)
    recover(work / 'damaged', decoder, paths, [0], 'payload')


def storage():
    # One worker, two equal bands per frame, one millisecond per call.
    frame_kib = 2 * (512 + 4)
    service = Fraction(frame_kib * 1000, 32 * 1024) + 2
    backlog = 5 * service
    periods = 0
    assert service < 40
    while backlog > 0:
        backlog += service - 40
        periods += 1
    assert periods == 26
    print(f'{frame_kib * 25 / 1024:.2f} MiB/s, {float(service):.2f} ms, {periods} periods')


if __name__ == '__main__':
    if not __debug__:
        sys.exit('Enable assertions to run the checks')
    storage()
    with tempfile.TemporaryDirectory() as tmp:
        packets(Path(tmp))
    print('Pool, completion, quality, CRC and split-frame checks passed')
