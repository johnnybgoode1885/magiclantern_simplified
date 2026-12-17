"""Offline tests. Run after make with the fixture directory as the only argument."""
import hashlib
from pathlib import Path
import subprocess as sp
import sys

base = Path(__file__).resolve().parents[1]
data = Path(sys.argv[1]).resolve()
raw = (data/'usb-logs/PEPPER-REDIRECT-HOOKS.RAW').read_bytes()
mlv = data/'reference.MLV'


def run(*args, **kw):
    return sp.run(args, cwd=base, check=True, **kw).stdout


def compile_c(dest, *args):
    run('gcc', '-O2', '-fsanitize=undefined', '-fsanitize-undefined-trap-on-error',
        *args, '-o', 'build/'+dest)


compile_c('ownership', '-Wall', '-Werror', 'tests/ownership.c')
run('build/ownership')
run(sys.executable, '-B', 'tests/replay.py', data)
# Adapt only precision, buffer bounds and accepted shapes in a private
# build of the existing FHD decoder. Retain its independent bit parser.
text = (base/'../../tools/5d4_stream_lj92.c').read_text()
for src_text, replacement in [
        ('6u * 1024u', '48u * 1024u'), ('MAX_WIDTH 2232', 'MAX_WIDTH 4960'),
        ('input[pos] == 14', 'input[pos] == 12'), ('8192,8192', '2048,2048'),
        ('1 << 14','1 << 12'), ('packed << 14','packed << 12'), ('used += 14','used += 12'),
        ('width == 2232 && (height == 1261 || height == 936)', 'width == 4104 && height == 2166'),
        ('width == 1920 && height == 1080', 'width == 4960 && height == 2616'),
        ('width == 1280 && height == 720','width == 4096 && height == 2160')]:
    assert text.count(src_text) == 1, src_text
    text = text.replace(src_text,replacement)
(base/'build/decode12.c').write_text(text)
compile_c('decode12', 'build/decode12.c')
compile_c('canon12', '-Wall', '-Werror', 'tests/canon12.c')
# Build a target-sized fixture by reflecting the edges, preserving CFA parity.
# This is a codec test only. It contains no additional field of view.
def reflect(row, units, extra, stride):
    return row + b''.join(row[i*stride:(i+1)*stride] for i in range(units-2,units-2-extra,-1))


rows = [reflect(raw[t:t+6156],1026,214,6) for t in range(0,len(raw),6156)]
wide = reflect(b''.join(rows),1083,225,7440*2)
assert len(wide) == 4960*2616*3//2
noise = hashlib.shake_256(b'noise').digest(len(wide))
for w,h,source in [(4104,2166,raw), (4960,2616,wide), (4960,2616,noise)]:
    encoded = run('build/canon12', mlv, str(w), str(h), input=source, stdout=sp.PIPE)
    decoded = run('build/decode12', str(w), str(h), input=encoded, stdout=sp.PIPE)
    assert source == decoded
    bpp = 8*len(encoded)/(w*h)
    print('Two-component reference', w,h, 'bytes',len(encoded),'bits/pixel',round(bpp,3),
          'wide equivalent MB/s', round(bpp*4960*2616*25/8e6,2), 'bit exact')

    # Reference selection for a future variable-length sender. Never truncate
    # compressed data or pass an oversized frame to the USB queue as valid.
    mode, block = ('SOF3', encoded) if len(encoded)<len(source) else ('RAW12', source)
    assert len(block) <= len(source)
    assert (mode == 'RAW12') == (source is noise)
    if w == 4960:
        budget = int(390.411e6/25)
        print('selected',mode,len(block),'bytes, per-frame budget',budget,
              'surplus',budget-len(block),'bytes')
        assert (len(block)>budget) == (source is noise)

# Tile a recorded 1920 x 1080 FHD frame to exercise actual RAW14 groups.
# A second synthetic case makes any row, CFA or split error visible.
compile_c('layout','-Wall','-Werror','tests/layout.c')
tiles = [tuple(map(int, line.split())) for line in run('build/layout', stdout=sp.PIPE).splitlines()]
text = (base/'../../tools/5d4_stream_lj92.c').read_text()
text = text.replace('6u * 1024u', '48u * 1024u').replace('MAX_WIDTH 2232','MAX_WIDTH 4960')
text = text.replace('width == 2232 && (height == 1261 || height == 936)','(width == 2496 || width == 2464 || width == 4960) && height == 2616')
(base/'build/decode14.c').write_text(text)
compile_c('decode14','build/decode14.c')
with mlv.open('rb') as f:
    f.seek(4444)
    head = f.read(6<<20)
clip = head[:head.index(b'\xff\xd9')+2]
image = run('build/decode14','1920','1080',input=clip,stdout=sp.PIPE)
assert len(image)==3360*1080
fifo = b''.join((image[i:i+3360]*3)[:9940] for i in range(0,len(image),3360))
fifo = (fifo*3)[:9940*2670]
for name, source in [('FHD tiled',fifo),('noise',hashlib.shake_256(b'raw14').digest(len(fifo)))]:
    parts = []
    size = 0
    for start, width, stride in tiles:
        plane = b''.join(source[i:i+stride] for i in range(start,start+2616*9940,9940))
        packet = run('build/canon12',mlv,str(width),'2616',input=plane,stdout=sp.PIPE)
        size += len(packet)
        part = run('build/decode14',str(width),'2616',input=packet,stdout=sp.PIPE)
        assert part == plane
        parts.append([part[i:i+stride] for i in range(0,len(part),stride)])
    restored = b''.join(a+b for a,b in zip(*parts))
    expected = b''.join(source[y*9940+784:y*9940+784+8680] for y in range(48,48+2616))
    assert restored == expected and len(restored) == 4960*2616*14//8
    print('RAW14', name, tiles, 'byte exact',size, 'bytes, MB/s at 25p', size/40000)


    single = run('build/canon12',mlv,'4960','2616','14',input=expected,stdout=sp.PIPE)
    roundtrip = run('build/decode14','4960','2616',input=single,stdout=sp.PIPE)
    assert roundtrip == expected and len(single)<48*1024**2
    print('Single RAW14',name,'byte exact',len(single),'bytes, MB/s at 25p',len(single)/40000)
