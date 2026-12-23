"""Build just the selector's raster text from a local EOS 5D4 1.3.3 ROM."""
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import struct
import sys

def face_data(path):
    rom = path.read_bytes()
    start = 0x1e604f0
    if sha256(rom).hexdigest() != 'f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159':
        raise ValueError("expected the reference LOGS/ROM1.BIN from 5D4 1.3.3")
    tag, count = struct.unpack_from('<II', rom, start)
    if (tag, count) != (0x4ffff, 13):
        raise ValueError('unexpected font directory')
    key, off = struct.unpack_from('<II', rom, start+8+6*8)
    pos = start+4+off
    size, = struct.unpack_from('<I', rom, pos)
    data = rom[pos+4:pos+4+size]
    if key != 0x10000007 or sha256(data).hexdigest() != 'f631a600758edb5dc7784b54fa859b4891ac90f41a60a3cb7781c8257709fa4b':
        raise ValueError('unrecognized font')
    return data

# Text, pixel size, horizontal limit
labels = [
    ('USB connection', 32, 490),
    ('PTP', 32, 265), ('PTP files', 32, 265), ('RAW video', 32, 265), ('Webcam', 32, 265),
    ('Camera control', 26, 300), ('Requires helper', 26, 300),
    ('RAW streaming', 26, 300), ('Live preview', 26, 300),
    ('Unavailable', 26, 300), ('Select', 26, 120), ('SET', 22, 55),
    ('OK', 26, 62), ('Busy. Select again.', 25, 360),
    ('File storage', 32, 265), ('SD card (read/write)', 25, 300),
    ('Camera FS', 32, 265), ('SD RW (LV read only)', 25, 300),
    ("Don't ask again", 26, 240), ('INFO', 22, 56)
]

def generate(path):
    from PIL import ImageFont
    data = face_data(path)
    print('/* Generated locally from CUD Gothic Regular. No runtime font reader. */')
    print('#define USB_CUD_MENU 1')
    print('static const unsigned short usb_offsets[] = {')
    encoded = bytearray()
    for text, size, limit in labels:
        font = ImageFont.truetype(BytesIO(data), size, layout_engine=ImageFont.Layout.BASIC)
        if font.getname() != ('CUD Gothic', 'Regular'):
            raise ValueError('unexpected face')
        print(len(encoded), end=', ')
        mask = font.getmask(text, mode='L')
        width, height = mask.size
        if not (0 < width <= limit and 0 < height <= size):
            raise ValueError((text,width,height))
        encoded.extend(struct.pack('<HB',width,height))
        # Runs of up to 16 pixels, 4-bit coverage. Skip transparent runs in camera.
        previous = -1
        for v in bytes(mask):
            shade = (v+8)//17
            if shade == previous and encoded[-1] < 240:
                encoded[-1] += 16
            else:
                encoded.append(shade)
            previous = shade
    if len(encoded) >= 65536:
        raise ValueError('label table overflow')
    print(len(encoded), '};')
    print('static const unsigned char usb_masks[] = {')
    for i in range(0,len(encoded),32):
        print(','.join(map(str,encoded[i:i+32]))+',')
    print('};')

if __name__=='__main__':
    generate(Path(sys.argv[1]))
