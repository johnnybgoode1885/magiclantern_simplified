"""Build the 5D4 menu index and RLE8 help pages using ML's own RBF font."""
from itertools import groupby
from pathlib import Path
from struct import pack, unpack_from
import sys

pages = [
    ("About", "Magic Lantern on the EOS 5D Mark IV", [
        "This development build targets firmware 1.3.3. Test your settings on a spare card before an important shoot.",
        "Keep the ML folder and autoexec.bin together. This package assumes a camera already set up to boot Magic Lantern.",
    ]),
    ("Magic Lantern menu|Help|Press INFO", "Finding help", [
        "Highlight a setting and press INFO to read its guide. Turn the wheel to browse the pages.",
        "For RAW recording, start with RAW video. Check RAW card and 1080p format before the first take.",
        "If a take stops early, see Save RAW video status. Keep a copy of the log with the test clip.",
    ]),
    ("RAW video|Frame rate|Resolution|Crop factor", "RAW video", [
        "Select the movie size in Canon's menu. Open RAW video to check the resolution and crop before framing your shot.",
        "With a 25 fps source, 12.5 fps saves alternate frames. This halves the number of frames written per second.",
        "Record a short test. Check playback and frame timing on a computer before recording a long take.",
    ]),
    ("RAW card|Canon video|Write while recording|Time left", "Choosing a card", [
        "Other card sends the MLV to RAW4K on the card Canon is not using. Check both cards for free space.",
        "Time left estimates minutes and seconds for 1080p RAW-only takes. Scene detail and noise change file sizes.",
        "For 1080p on the same card, turn Canon video off to avoid writing both files at once.",
    ]),
    ("1080p format|Sound|Spare memory|Frame buffers", "1080p recording", [
        "14-bit keeps full precision. 12-bit and 10-bit reduce precision. All three use Canon tables.",
        "Sound records 48 kHz mono audio in the lossless 1080p modes. Check a test clip for audio.",
        "Spare memory can add frame buffers. More buffers absorb brief delays but cannot increase card speed.",
    ]),
    ("Histogram|Waveform|Global Draw|Zebras|LCD aid|Peak threshold|False color low|False color high|Shutter angle|RAW histogram", "Checking exposure", [
        "Global Draw in idle 1080p25 LCD view shows focus detail in a center crop or false color over the luma range.",
        "Shutter angle uses rounded shutter speed. Preview colors reflect processed brightness.",
        "All RAW modes. Guide shows stops to clipping and blue dots near black. Packed RAW uses nominal levels. 0.1% ignores five peaks per plane.",
    ]),
    ("Debug|Image buffers|Save RAW video status|Modules|Log settings", "Collecting diagnostics", [
        "After an unexpected stop, use Save RAW video status. Keep RAWVIDEO.TXT with your notes about the mode, frame rate and cards.",
        "Image buffers helps identify the current image layout. Note whether you were in Photo or Movie Live View.",
        "Log settings saves sampled 1080p RAW exposure and mode changes to RAW4K.LOG after recording.",
    ]),
]

font = (Path(__file__).resolve().parents[2] / 'data/fonts/argnor23.rbf').read_bytes()
size, _, height, _, first, last, _, widths, glyphs = unpack_from('<9I', font, 72)


def draw(rows, y, text, color):
    x = 32
    for ch in text.encode('ascii'):
        if not first <= ch <= last:
            raise ValueError(text)
        start = glyphs + (ch - first) * size
        width = font[widths + ch - first]
        if x + width > 688 or y + height > 480:
            raise ValueError(text)
        for j in range(height):
            for i in range(width):
                if font[start + j * (size // height) + i // 8] & (1 << (i % 8)):
                    rows[y+j][x+i] = color
        x += width


def render(number, title, paragraphs):
    rows = [bytearray([2]) * 720 for _ in range(480)]
    draw(rows, 22, title, 15)
    draw(rows, 432, f'5D4   /   1.3.3                   Wheel to browse                 {number} of {len(pages)}', 5)
    y = 76
    for paragraph in paragraphs:
        line = ''
        for word in paragraph.split():
            candidate = (line + ' ' + word).strip()
            if sum(font[widths + ord(c) - first] for c in candidate) > 656:
                draw(rows, y, line, 1)
                line = word
                y += 28
            else:
                line = candidate
        draw(rows, y, line, 1)
        y += 44
    if y > 440:
        raise ValueError(title)

    data = bytearray()
    for row in reversed(rows):
        for color, pixels in groupby(row):
            count = len(list(pixels))
            while count:
                run = min(count, 255)
                data.extend((run, color))
                count -= run
        data.extend((0, 0))
    data.extend((0, 1))
    palette = bytearray(1024)
    for index, rgb in [(1, 0xffffff), (5, 0x00ffff), (15, 0xffff00)]:
        palette[4*index:4*index+4] = pack('<I', rgb)
    return (pack('<2sIHHI', b'BM', 1078+len(data), 0, 0, 1078) +
            pack('<IiiHHIIiiII', 40, 720, 480, 1, 8, 1, len(data), 0, 0, 256, 0) +
            palette + data)


if __name__ == '__main__':
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    index = []
    for n, (labels, title, paragraphs) in enumerate(pages, 1):
        (out / f'page-{n:03}.bmh').write_bytes(render(n, title, paragraphs))
        index.extend(f'{n:03} {label}\n' for label in labels.split('|'))
    (out / 'menuidx.dat').write_bytes(''.join(index).encode('ascii'))
