"""Render optional USB selector labels from a user-supplied standalone font."""
from pathlib import Path
import struct
import sys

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
    with path.open('rb') as font_file:
        if font_file.read(4) not in (b'OTTO', b'\x00\x01\x00\x00'):
            raise ValueError("expected a standalone OpenType or TrueType font")
    print('/* Generated locally from USB_MENU_FONT. No runtime font reader. */')
    print('#define USB_RASTER_MENU 1')
    print('static const unsigned short usb_offsets[] = {')
    encoded = bytearray()
    for text, size, limit in labels:
        font = ImageFont.truetype(str(path), size, layout_engine=ImageFont.Layout.BASIC)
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
