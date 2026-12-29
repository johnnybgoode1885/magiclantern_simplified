"""Check all 53 G'MIC exports directly against the pinned Film-Luts archive."""
from collections import Counter
import hashlib
from pathlib import Path
import sys
import tempfile
from zipfile import ZipFile

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import filmtab
from pack import catalog


def verify(archive):
    keys = filmtab.ORIGINAL + filmtab.EXTRA
    count = Counter()
    manifest = filmtab.filmluts.sums()
    b, g, r = np.indices((9, 9, 9))
    samples = np.stack([r, g, b], -1).reshape(729, 3) / 8
    with ZipFile(archive) as z, tempfile.TemporaryDirectory() as tmp:
        for index, (key, (name, family, expected)) in enumerate(zip(keys, catalog(), strict=True)):
            if family != 'patdavid':
                continue
            film = filmtab.films.FILMS[key]
            rel = 'luts/' + Path(film['lut']).relative_to('filmluts').as_posix()
            data = z.read(f'Film-Luts-{filmtab.filmluts.COMMIT}/{rel}')
            if hashlib.sha256(data).hexdigest() != manifest[rel] or not data.startswith(b'# Created by: G\'MIC'):
                raise ValueError(f'Unverified export {rel}')
            cube = Path(tmp) / (key + ".cube")
            cube.write_bytes(data)
            values = filmtab.lut.load(cube, 'photo').apply_encoded(samples)
            if np.clip(values * 255, 0, 255).round().astype(np.uint8).tobytes() != expected:
                raise ValueError(f'Changed rendering for {name}')
            count[rel.split('/')[1]] += 1
            print(index, name, rel, sep='\t')
    if sum(count.values()) != 53:
        raise ValueError(count)
    print(count, file=sys.stderr)


if __name__ == '__main__':
    verify(sys.argv[1])
