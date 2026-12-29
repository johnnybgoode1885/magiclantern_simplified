"""Build a fresh 5D4 card ZIP. Never recursively archive an old staging tree."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[1]
FILM = ROOT / 'modules/filmlook'
STAGE = PORT / 'build/zip'
sys.path.insert(0, str(FILM))
from pack import GRID, card_data


def card_files():
    yield 'autoexec.bin'
    yield 'ML/README'
    for pattern in ('cropmks/*.bmp', 'vram/*.lut', 'fonts/*.rbf'):
        for src in (ROOT / 'data').glob(pattern):
            yield 'ML/' + str(src.relative_to(ROOT / 'data')).replace('vram/', 'data/')
    for pattern in ('*.lua', 'lib/*.lua'):
        for src in (ROOT / 'scripts').glob(pattern):
            yield 'ML/' + str(src.relative_to(ROOT))
    yield 'ML/doc/menuidx.dat'
    for page in (STAGE / 'ML/doc').glob('page-[0-9][0-9][0-9].bmh'):
        yield str(page.relative_to(STAGE))
    yield 'ML/modules/5D4_133.sym'
    modules = {Path(line).stem for line in (PORT / 'modules.5d4').read_text().splitlines()}
    modules.update(line for line in (PORT / 'modules.included').read_text().splitlines()
                   if line and not line.startswith('#'))
    for name in sorted(modules):
        yield 'ML/modules/' + name + '.mo'


def package(output, enabled):
    symbols = subprocess.check_output(['arm-none-eabi-nm', '-S', PORT / 'build/menu.o'], text=True)
    if not re.search(r'\b[bB] h264_code$', symbols, re.M):
        raise ValueError('Expected uninitialized encoder storage. Rebuild menu.o')
    usb = subprocess.check_output(['arm-none-eabi-nm', ROOT / 'modules/usbplus/build/rawusb.o'], text=True)
    if 'usb_masks' in usb:
        raise ValueError('Private menu labels cannot be packaged. Rebuild without USB_MENU_FONT')
    data = card_data()
    module = (STAGE / 'ML/modules/filmlook.mo').read_bytes()
    if b'ML/data/FILM.LUT' not in module or any(
            data[i:i+GRID] in module for i in range(0, len(data), GRID)):
        raise ValueError('Stale embedded Filmlook tables. Rebuild filmlook.mo')
    notices = [ROOT / 'COPYING', ROOT / 'src/size_glyphs_5d4.OFL.txt', FILM / 'SOURCES.md']
    notices.extend(FILM / 'licenses' / name for name in (
        'CHANGELOG.txt', 'FilmLuts.txt', 'RecipeLab.txt', 'Spectral.txt', 'SPEKTRAFILM_LICENSE.txt'))
    with tempfile.TemporaryDirectory(dir=output.parent) as folder:
        tmp = Path(folder) / output.name
        with ZipFile(tmp, 'w', ZIP_DEFLATED) as z:
            z.comment = (ROOT / 'src/zip.txt').read_bytes()
            for name in card_files():
                z.write(STAGE / name, name)
            for name in enabled:
                z.writestr('ML/SETTINGS/' + name + '.en', b'')
            for marker in (STAGE / 'ML/modules').glob('*.hid'):
                if marker.stem not in enabled:
                    z.writestr('ML/modules/' + marker.name, b'')
            z.writestr('ML/data/FILM.LUT', data)
            for path in notices:
                z.write(path, 'ML/NOTICE/' + path.name)
            icons = (ROOT / 'src/menu_icons_5d4.h').read_text().split('*/', 1)[0]
            z.writestr('ML/NOTICE/Tabler.txt', icons[2:].strip() + '\n')
        tmp.replace(output)


if __name__ == '__main__':
    package(Path(sys.argv[1]), sys.argv[2:])
