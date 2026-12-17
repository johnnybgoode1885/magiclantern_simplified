"""Compile the shared 70D cropmark assets to sparse internal LCD guides."""
from pathlib import Path
from struct import unpack_from

root = Path(__file__).resolve().parents[2] / 'data'
assets = ['cropmks_rle/hd_ta.bmp', 'cropmks/CineSco2.bmp', 'cropmks/PhiVideo.bmp',
          'cropmks/PhiPhoto.bmp', 'cropmks/CrssMtr2.bmp', 'cropmks/Passport.bmp']


def decode(data):
    """Read only the bottom-up RLE8 format used by the bundled files."""
    pos, = unpack_from('<I', data, 10)
    w, h, planes, bits, codec = unpack_from('<iiHHI', data, 18)
    if (data[:2], planes, bits, codec) != (b'BM', 1, 8, 1) or (w,h) not in ((720,480),(360,240)):
        raise ValueError('expected a bundled RLE8 cropmark')
    buf = bytearray(w*h)
    x = y = 0
    while True:
        n, value = unpack_from('BB', data, pos)
        pos += 2
        if n:
            run = bytes([value])*n
        elif value == 0:
            x, y = 0, y+1
            continue
        elif value == 1:
            return w, h, buf
        elif value == 2:
            dx, dy = unpack_from('BB', data, pos)
            pos += 2
            x, y = x+dx, y+dy
            continue
        else:
            run = data[pos:pos+value]
            pos += value + value%2
        if x+len(run)>w or y>=h:
            raise ValueError('cropmark run outside image')
        start = (h-1-y)*w+x
        buf[start:start+len(run)] = run
        x += len(run)


def points(name):
    width, height, pixels = decode((root/name).read_bytes())
    scale = 720//width
    cells = {}
    for i, ink in enumerate(pixels):
        if not ink:
            continue
        x, y = i%width*scale, i//width*scale
        if ink == 2:
            if 'hd_ta' in name:
                continue
            if 'CineSco2' in name and (y<89 or y>390):
                continue
        # Keep one sample per 6x4 tile. The high bit marks the second
        # safe-area boundary. The lower 15 bits encode a 240x120 lattice.
        cells[x//6,y//4] = y//4*240+x//3 + (32768 if ink == 5 and 'hd_ta' in name else 0)
    return sorted(cells.values())


def generate():
    sizes = []
    print('/* Generated from the bundled cropmarks by crop_points.py. */')
    for index, name in enumerate(assets):
        values = points(name)
        sizes.append(len(values))
        print(f'static const uint16_t crop_template_{index}[] = {{')
        for i in range(0,len(values),16):
            print('    '+','.join(map(str,values[i:i+16]))+',')
        print('};')
    print('static const struct { const uint16_t *points; unsigned count; } crop_templates[] = {')
    for index, count in enumerate(sizes):
        print(f'    {{crop_template_{index},{count}}},')
    print('};')
    print(f'#define CROP_POINTS_MAX {max(sizes)}')


if __name__ == '__main__':
    generate()
