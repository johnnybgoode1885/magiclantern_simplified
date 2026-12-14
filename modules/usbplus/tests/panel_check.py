"""Check seven preview PNGs against ARM output and the real ML palette."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from PIL import Image

tests = Path(__file__).resolve().parent
root = tests.parents[2]
palette = (root/'src/bmp.c').read_text().split('static uint32_t indexed2rgbLUT[RGB_LUT_SIZE] = {',1)[1].split('};',1)[0]
colors = [bytes.fromhex(s) for s in re.findall(r'0x..([a-f0-9]{6})',palette)]
assert len(colors)==80
out = Path(sys.argv[1]).resolve()
out.mkdir(exist_ok=True)
with tempfile.TemporaryDirectory() as tmp:
    arm, host = Path(tmp)/'panel', Path(tmp)/'preview'
    subprocess.run(['arm-none-eabi-gcc','-Os','-march=armv5te','-ffreestanding','-nostdlib',
                    '-Wl,-e,_start',tests/'panel_arm.c','-o',arm],check=True)
    subprocess.run(['cc','-O2',tests/'panel_preview.c','-lpng','-o',host],check=True)
    frames = subprocess.check_output(['qemu-arm','-cpu','cortex-r5',arm],timeout=10)
    assert len(frames)==8*960*540
    for i in range(8):
        path=out/f'panel-{i}.png'
        subprocess.run([host,str(i),path],check=True,cwd=root)
        rows=[(i*540+y)*960+120 for y in range(30,510)]
        visible=b''.join(frames[p:p+720] for p in rows)
        with Image.open(path) as image:
            assert image.size==(720,480) and image.mode=='RGB'
            assert image.tobytes()==b''.join(map(colors.__getitem__,visible))
        print(f'page {i}: all 345600 pixels match ARM and ML colors')
