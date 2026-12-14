"""Read Filmlook's separately licensed tables in saved menu order."""
import csv
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
GRID = 729 * 3
COUNTS = {'model': 9, 'spektrafilm': 17, 'patdavid': 53}


def grids(source, root=HERE):
    if source == 'model':
        rows = re.findall(r'^\{\n(.*?)^\},$', (root / 'stocks.h').read_text(), re.M | re.S)
        return [bytes(map(int, re.findall(r'\d+', row))) for row in rows]
    data = bytearray()
    with (root / 'data' / (source + '.csv')).open(newline='') as f:
        for row in csv.reader(f):
            if len(row) != 28 or row[-1] or any(not x.isdecimal() for x in row[:-1]):
                raise ValueError(f'Invalid RGB row in {source}')
            data.extend(map(int, row[:-1]))
    return [bytes(data[i:i+GRID]) for i in range(0, len(data), GRID)]


def catalog(root=HERE):
    tables = {s: grids(s, root) for s in COUNTS}
    for s, count in COUNTS.items():
        if len(tables[s]) != count or any(len(g) != GRID for g in tables[s]):
            raise ValueError(f'Unexpected grid count or size in {s}')
    entries = re.findall(r'^\{"([^"]+)",\d+,\d+,LOOK\((\w+),(\d+),(\d+)\)\},$',
                         (root / 'catalog.h').read_text(), re.M)
    seen = set()
    slot = 0
    for name, source, row, index in entries:
        if (source, row) in seen or int(index) != (0 if source == 'model' else slot):
            raise ValueError(f'Invalid catalog entry for {name}')
        seen.add((source, row))
        yield name, source, tables[source][int(row)]
        slot += source != 'model'
    if len(seen) != sum(COUNTS.values()):
        raise ValueError('Incomplete catalog')


def card_data():
    return b''.join(grid for _, source, grid in catalog() if source != 'model')


def write_sources(records, recipes, root):
    """Write the editable inputs. Only camera builds use the packed card order."""
    (root / 'data').mkdir(exist_ok=True)
    groups = {s: [] for s in COUNTS}
    entries = ['/* Saved menu order. LOOK(source, source row, card slot). See SOURCES.md. */']
    slot = 0
    for meta, source, grid in records:
        if len(grid) != GRID:
            raise ValueError(meta)
        entries.append('{%s,LOOK(%s,%d,%d)},' %
                       (meta, source, len(groups[source]), 0 if source == 'model' else slot))
        groups[source].append(grid)
        slot += source != 'model'
    if {k: len(v) for k, v in groups.items()} != COUNTS:
        raise ValueError('Unexpected source counts')
    (root / 'catalog.h').write_text('\n'.join(entries) + '\n')
    lines = ['/* SPDX-License-Identifier: GPL-2.0-only', ' * M-Film model samples. See SOURCES.md. */',
             'static const film_grid model[] = {']
    for grid in groups.pop('model'):
        lines.append('{')
        for i in range(0, GRID, 27):
            lines.append(''.join('{%d,%d,%d},' % tuple(grid[j:j+3]) for j in range(i, i+27, 3)))
        lines.append('},')
    (root / 'stocks.h').write_text('\n'.join(lines) + '\n};\n')
    for source, values in groups.items():
        with (root / 'data' / (source + '.csv')).open('w', newline='') as out:
            writer = csv.writer(out, lineterminator='\n')
            for grid in values:
                for i in range(0, GRID, 27):
                    writer.writerow([*grid[i:i+27], ''])
    (root / 'recipes.h').write_text(
        '/* SPDX-License-Identifier: MIT\n * Recipe Lab v1.7.0, copyright (c) 2026 André Domingues. See licenses/RecipeLab.txt. */\n'
        'static const struct recipe { const char *name; signed char sat,con,a,g; unsigned short factor; int sepia; } recipes[] = {\n'
        + recipes + '\n};\n')
