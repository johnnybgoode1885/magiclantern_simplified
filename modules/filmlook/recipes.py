"""Extract only the MIT v1.7.0 recipe settings. See licenses/RecipeLab.txt."""
import hashlib
from pathlib import Path
import re
import sys


def recipes(path):
    source = Path(path).read_bytes()
    if hashlib.sha256(source).hexdigest() != '6e6a706c281374afc47e7954dd79fb98621abc1029d47de855af33595661a959':
        raise ValueError('Expected Recipe Lab v1.7.0 Recipes.java (see SOURCES.md)')
    factors = dict(VIVID=118, PORTRAIT=94, NEUTRAL=90, LANDSCAPE=110, MONO=0, SEPIA=0)
    rows = []
    for line in source.decode().splitlines():
        match = re.search(r'new Recipe\(\w+,\s*("[^"]+"),\s*(.*)\)', line)
        if match:
            a = [x.strip() for x in match[2].split(',')]
            if len(a) > 8 and a[8] != '0':
                continue
            rows.append('{%s,%s,%s,%s,%s,%d,%d},' % (
                match[1], a[1], a[2], a[6], a[7], factors.get(a[0], 100), int(a[0] == 'SEPIA')))
    if len(rows) != 71:
        raise ValueError('Unexpected recipe count')
    return '\n'.join(rows)


if __name__ == '__main__':
    print(recipes(sys.argv[1]))
