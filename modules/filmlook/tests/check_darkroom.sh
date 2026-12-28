#!/bin/sh
# Usage: sh tests/check_darkroom.sh /path/to/full-size-5D4.CR2
# Outputs live only in a fresh temporary directory. Python needs Pillow.
set -eu
ulimit -c 0
src=$(realpath "$1")
cd "$(dirname "$0")/.."
work=$(mktemp -d /tmp/filmlook-test.XXXXXXXX)
trap 'rm -rf "$work"' EXIT
mkdir "$work/host" "$work/card"
cc -O3 tests/dark_adjust.c -o "$work/adjust"
"$work/adjust"
cc -O3 tests/darkroom.c -o "$work/replay"
cc -O3 tests/dark_job.c -o "$work/job"
arm-none-eabi-gcc -mcpu=cortex-r4 -marm -O2 -nostartfiles -ffreestanding -Wl,-e,_start \
    tests/dark_arm.c -o "$work/arm" -lc -lgcc
cd "$work"
sha256sum "$src" > before
./replay "$src" host packed
qemu-arm -cpu cortex-r5 ./arm < packed > arm.JPG
cmp host/0.JPG arm.JPG
(cd card && ../job "$src" ../packed)
cmp card/F01_0001.JPG card/F01_0002.JPG
sha256sum -c before
python3 - <<'PY'
from pathlib import Path
from PIL import Image
from hashlib import sha256
def pixels(path):
    with Image.open(path) as im:
        assert im.size==(6720,4480)
        return sha256(im.tobytes()).digest()
variants=[pixels(Path('host')/(name+'.JPG')) for name in ('clean','grain','halo','0')]
assert variants[0]!=variants[1] and variants[2]!=variants[3]
# A uniformly dark photo can have no highlights to spread.
print(len(set(variants)), 'distinct Portra renders from four effect settings')
assert len(list(Path('card').iterdir())) == 3
for f,name in [('F01_0001.JPG','Kodak Portra 400'),('F08_0001.JPG','Kodak Tri-X 400')]:
    with Image.open(Path('card')/f) as im:
        im.load()
        tags=im.getexif()
        assert im.size==(6720,4480) and im.format=='JPEG'
        assert tags[270]=='TEST0012.CR2 / '+name and tags[305]=='Filmlook'
        assert tags[274] in range(1,9) and len(tags[306])==19
        if 'Tri-X' in name:
            r,g,b=im.split()
            assert r.tobytes()==g.tobytes()==b.tobytes()
print('Darkroom host, simulated card and ARM replay passed')
PY
