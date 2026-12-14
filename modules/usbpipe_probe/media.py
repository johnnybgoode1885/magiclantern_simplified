"""Create a sparse, immutable in-module FAT12 test disk."""
from pathlib import Path
import tempfile,subprocess
with tempfile.TemporaryDirectory() as t:
    d=Path(t)
    a=d/'test.img'
    f=d/'HELLO.TXT'
    f.write_bytes(b'5D4 RAM disk. Neither camera card is exported.\r\n')
    subprocess.run(['mkfs.fat','--invariant','-F','12','-n','MLRAM','-C',a,'1440'],check=True)
    subprocess.run(['mcopy','-i',a,f,'::HELLO.TXT'],check=True)
    data=a.read_bytes()
    sectors=[(j//512,data[j:j+512]) for j in range(0,len(data),512) if any(data[j:j+512])]
    with Path('media.h').open('w') as h:
        print('static const struct {unsigned lba; uint8_t data[512];} blocks[] = {',file=h)
        for n,b in sectors: print('{%d,{'%n+','.join(map(str,b))+'}},',file=h)
        print('};',file=h)
