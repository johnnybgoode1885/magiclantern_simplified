"""Maintainer-only regeneration. Use the pinned MIT recipe source in SOURCES.md."""
import sys
import json
from pack import write_sources
import numpy as np
import os
sys.path.insert(0, os.environ['ML_LOOKS_DIR'])
import looks
from recipes import recipes
import filmtab
from filmtab import films
assert looks.stocks() == filmtab.ORIGINAL
assert len(films.FILMS) == 79
# Preserve the existing slide rendering even with newer M-Film sources.
import hashlib
from pathlib import Path
k64 = Path(os.environ.get('ML_K64_TABLES',filmtab.FILMS))/'spektra/kodachrome64.tab'
if hashlib.sha256(k64.read_bytes()).hexdigest() != '4b21eee8be81cc15c8a223026243da8211262aebaaff4701b4d4816204b4f4ab':
    raise ValueError('Set ML_K64_TABLES to the original Kodachrome directory (SOURCES.md)')

# Names as M-Film shows them (FILMS.md). The number is part of the film's name.
NAMES={'portra400': 'Kodak Portra 400',
       'cinestill800t': 'CineStill 800T',
       'ektar100': 'Kodak Ektar 100',
       'gold200': 'Kodak Gold 200',
       'superia400': 'Fujicolor Superia 400',
       'velvia50': 'Fujichrome Velvia 50',
       'hp5': 'Ilford HP5 Plus 400',
       'trix400': 'Kodak Tri-X 400',
       'kodachrome64': 'Kodak Kodachrome 64'}

records = []
b,g,r=np.indices((9,9,9))
grid = np.stack([r,g,b],-1).reshape(81,9,3).astype(np.float32)*(255/8)
for key in looks.stocks()+filmtab.EXTRA:
    rgb=filmtab.render(grid,key) if key in filmtab.EXTRA else looks.mfilm(grid,key)
    film=films.FILMS[key]
    halation=dict(portra400=3,cinestill800t=3,gold200=2,superia400=3).get(key,1)
    meta = '%s,%d,%d' % (json.dumps(NAMES.get(key, film['name'])), halation, film['balance'])
    source = ('model' if key in filmtab.ORIGINAL or key == 'cinestill400t' else
              'spektrafilm' if key in filmtab.spektra.KEYS else 'patdavid')
    records.append((meta, source, np.clip(rgb*255, 0, 255).round().astype(np.uint8).tobytes()))
write_sources(records, recipes(os.environ['ML_RECIPE_JAVA']), Path(__file__).resolve().parent)
