"""Compare the last 5D4 FHD session in RAW4K.LOG with its MLV chunks."""
import argparse
import ctypes
from pathlib import Path
import re
import subprocess
import tempfile

from check_fhd import decode, frames


def check(log, clips, lib):
    sessions = re.split(r' FHD-LJ92 ', log)
    if len(sessions) < 2:
        raise ValueError('No FHD session')
    lines = sessions[-1].splitlines()
    header = re.match(r'(\d+)x(\d+) \(cap 2248x1265\) (\d+)-bit ', lines[0])
    if not header:
        raise ValueError('Unknown recorder geometry')
    w, h, bits = map(int, header.groups())
    if (w, h) not in {(2232, 1261), (1920, 1080), (1280, 720), (2232, 936)} or bits != 14:
        raise ValueError('Exact source comparisons require a supported 14-bit mode')
    expected, changed = {}, set()
    summary = None
    for line in lines:
        if line.startswith('LJVERIFY '):
            summary = re.fullmatch(r'LJVERIFY good=(\d+) rejected=(\d+) changed=(\d+)', line)
        if line.startswith('LJJOB '):
            fields = line.split()[1:]
            if len(fields) != 25:
                raise ValueError('Incomplete job')
            values = [int(v, 16 if i in (3, 12) else 10) for i, v in enumerate(fields)]
            frame, size, invalid = values[0], values[14], values[15]
            if invalid:
                changed.add(frame)
            elif size:
                if frame in expected:
                    raise ValueError(f'Duplicate job for frame {frame}')
                expected[frame] = size, values[16:]
    if not summary or not expected or min(32, int(summary[1])) != len(expected):
        raise ValueError('No complete success trace for the last session')
    seen = set()
    for clip in clips:
        for frame, payload in frames(clip, numbered=True):
            if frame in changed:
                raise ValueError(f'Invalidated frame {frame} reached the file')
            if frame not in expected:
                continue
            size, samples = expected[frame]
            if frame in seen or not 0 <= len(payload)-size <= 3 or payload[size-2:size] != b'\xff\xd9':
                raise ValueError(f'Duplicate or wrong JPEG size for frame {frame}')
            image = decode(lib, payload[:size], (w, h))
            actual = [int(image[y, x]) for y in (0, h*9//10, h-1)
                      for x in (0, w//16*8, w-8)]
            if actual != samples:
                raise ValueError(f'Frame {frame} decoded {actual}, expected {samples}')
            seen.add(frame)
    if seen != expected.keys():
        raise ValueError(f'Missing frames {sorted(expected.keys() - seen)}')
    print(f'{len(seen)} frames matched at nine positions each. {summary[0]}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('decoder', type=Path, help='MLV-App liblj92/lj92.c')
    parser.add_argument('clips', type=Path, nargs='+')
    args = parser.parse_args()
    if not __debug__:
        parser.error('Enable assertions for validation')
    with tempfile.TemporaryDirectory() as tmp:
        library = Path(tmp) / 'lj92.so'
        subprocess.run(['cc', '-O3', '-shared', '-fPIC', args.decoder, '-lm', '-o', library], check=True)
        check(args.log.read_text(errors='replace'), args.clips, ctypes.CDLL(str(library)))
