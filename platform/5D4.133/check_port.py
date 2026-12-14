"""Offline 5D4.133 regression checks. Pass the path to the fixture directory."""
import hashlib
import importlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

port = Path(__file__).resolve().parent
root = port.parents[1]
research = Path(sys.argv[1])
rom = (research / 'LOGS/ROM1.BIN').read_bytes()
logs = research / 'data/usb-logs'
constants = (port / 'consts.h').read_text()


def value(source, name):
    return int(re.search(r'#define\s+' + name + r'\s+(\w+)', source)[1], 0)


fps = (root / 'src/fps-engio.c').read_text().split('#elif defined(CONFIG_5D4)', 1)[1]
clock = value(fps, 'TG_FREQ_BASE')
assert clock == 50_000_000
registers = (port / 'fps-engio_per_cam.h').read_text()
for i, ticks in enumerate((1210, 1768, 1444, 1210, 900)):
    reg, pair, duplicate, copy, last, single = struct.unpack_from('<6I', rom, 0xe2df70 + 128*i)
    assert reg == value(registers, 'FPS_REGISTER_A') == duplicate - 4 == last - 8
    assert pair == copy == (ticks - 1) * 0x10001 and single == ticks - 1
    assert last + 4 == value(registers, 'FPS_REGISTER_B')

# Saved 1080p25 baseline. Canon alternates between adjacent VSize values.
rows = json.loads((logs / 'vsize-fifth-run/result.json').read_text())['probe_words']
line, base = divmod(int(rows[0][1], 16), 65536)
assert line == 1210 and base == 1652
assert clock / line / (base + 1) < 25 < clock / line / base
grants = json.loads((logs / 'srm-grant-size-first-run/summary.json').read_text())
for mode in ('4k25', 'fhd25', 'hfr100'):
    assert int(grants[mode]['grant']['size'], 16) == value(constants, 'SRM_BUFFER_SIZE')

# Native setters, ComMgr and the Custom Controls property on 1.3.3.
def word(offset):
    return struct.unpack_from('<I', rom, offset)[0]

for table, reg in [(0xe31494, 0xd0037a70), (0xe3108c, 0xd00375b4), (0xe319ac, 0xd0037b8c)]:
    for mode in range(9):
        entry = table + 16*mode
        assert word(entry) == reg and word(entry+8) == 0xffffffff
        assert word(entry+4) == word(0xe31494 + 16*mode + 4)

assert word(0x3b9c34) == 0x6668 and rom[0x3b9c48:0x3b9c4f] == b'ComMgr\0'
assert word(0x480304) + 2 == 0x80010007 and word(0x480328) == 0x469e8
assert rom[0x4800fd] == rom[0x480151] == 6
assert word(0xebf63c) == 1 and word(0xebf654) == 3
assert [word(0xebefe0 + 20*i) for i in range(3)] == [0, 1, 2]
assert word(0x147468) == word(0x147a28) == 0xfeb82484
assert word(0x147498) == 0x9fe8 and word(0x147a98) == 0xbffff000
assert struct.unpack_from('<3I', rom, 0x1474fc) == (0x0fff1fff, 0x7ffffffe, 0x7fffe)
for offset, reg in [(0xb5ede8, 0x7048), (0xb5ee10, 0x705c), (0xb5ee20, 0x7008),
                    (0xe2de68, 0x7134), (0xe2de90, 0x7148)]:
    assert struct.unpack_from('<3I', rom, offset) == (0xd0000000 + reg, 1 if reg == 0x7008 else 4, 0xffffffff)

edmac = (root / 'src/edmac.c').read_text().split('edmac_bases_5d4[50]')[1].split('};')[0]
bases = [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', edmac)]
assert len(bases) == 50
for channel, base in enumerate(bases):
    addr, flags = struct.unpack_from('<II', rom, 0xb82484 + 8*channel)
    assert addr == base and flags & 3 == (1 if channel < 26 else 2)
assert value(constants, 'RAW_LV_EDMAC_CHANNEL_ADDR') == bases[8]
assert value(constants, 'MEM1_WR2_EDMAC_CHANNEL_ADDR') == bases[2]

with zipfile.ZipFile(port / 'build/magiclantern.zip') as archive:
    assert archive.testzip() is None
    names = set(archive.namelist())
    assert {n for n in names if n.endswith('.mo')} == {
        'ML/modules/'+p.name for p in (port/'build/zip/ML/modules').glob('*.mo')}
    assert not {'ML/modules/dual_iso.mo','ML/modules/crop_rec.mo'} & names
    for name in names:
        if name.endswith('.mo'):
            assert archive.read(name) == (port/'build/zip'/name).read_bytes()
    labels = archive.read('ML/doc/menuidx.dat').decode('ascii').splitlines()
    pages = {label: int(n) for n, label in (line.split(' ', 1) for line in labels)}
    assert {'RAW video', '1080p format', 'Save RAW video status'} <= pages.keys()
    assert set(pages.values()) == set(range(1, 8))
    for page in set(pages.values()):
        data = archive.read(f'ML/doc/page-{page:03}.bmh')
        assert data[:2] == b'BM' and struct.unpack_from('<iiHHI', data, 18) == (720, 480, 1, 8, 1)
        assert data.endswith(b'\0\1') and sum(data[1078::2]) == 720*480
    enabled = {Path(n).stem for n in names if n.endswith('.en')}
    assert enabled == set('adv_int arkanoid bench edmac file_man filmlook lua mfconf mlv_lite'.split())
    for name in enabled:
        assert f'ML/modules/{name}.mo' in names and f'ML/modules/{name}.hid' not in names
    assert archive.read('ML/modules/edmac.mo') == (root / 'modules/dev_tools/edmac_5d4/build/edmac.mo').read_bytes()
    assert archive.read('ML/modules/5D4_133.sym') == (port / 'build/5D4_133.sym').read_bytes()
    assert archive.read('autoexec.bin') == (port / 'build/autoexec.bin').read_bytes()
    assert {'ML/fonts/argnor23.rbf', 'ML/scripts/hello.lua'} <= names
print('5 TG tables, 1080p25 baseline, 3 SRM grants, 50 EDMAC channels and package passed')

# Compare the compiled raw_info and both host RAWI writers against the
# 5D4's second calibration (D65) in the DNG camera database.
db = (root / 'modules/raw_video/mlv_rec/dng/camera_id.h').read_text()
model = db.split('0x80000349,', 1)[1]
d65 = re.findall(r'\{\s*([-0-9, ]+)\}', model)[1]
expected = (21, *(int(x) for x in d65.split(',')))
assert len(expected) == 19
symbols = (port / 'build/5D4_133.sym').read_text()
raw_addr = int(re.search(r'^([0-9a-f]+) raw_info$', symbols, re.M)[1], 16)
base = int(re.search(r'^RESTARTSTART\s*=\s*(\w+)', (port / 'Makefile').read_text(), re.M)[1], 0)
binary = (port / 'build/magiclantern.bin').read_bytes()
for label in ('Show tasks', 'Show GUI events', 'Free Memory', 'Image buffers',
              'Global Draw', 'Histogram', 'Waveform', '5d4.scopes'):
    assert label.encode() + b'\0' in binary, label
with (research / 'LOGS/RAM4.BIN').open('rb') as dump:
    dump.seek(value(constants, 'MALLOC_STRUCT_ADDR'))
    pool = struct.unpack('<9I', dump.read(36))
    assert 0 < pool[7] <= pool[6] <= pool[2] <= pool[0]
    # Replay UYVY luma sampling at the corners and through all active rows.
    pitch = value(constants, 'YUV422_LV_PITCH')
    dump.seek(0x18d0800)
    canvas = dump.read(pitch * 506)
    luma = [sum((canvas[i+1], canvas[i+3])) // 2
            for y in range(506) for x in range(0, 900, 2)
            for i in [y*pitch + x*2]]
    assert len(luma) == 450*506 and max(luma) - min(luma) > 64
print('Compiled scope and debug controls, malloc pool and UYVY frame passed')
assert struct.unpack_from('<19i', binary, raw_addr - base + 20*4) == expected
assert not re.search(r'^#define\s+SHAD_GAIN_REGISTER\b', constants, re.M)

sys.path.insert(0, str(root / 'tools'))
stream = importlib.import_module('5d4_stream')
pepper = importlib.import_module('5d4_pepper_to_mlv')


def check_movie(path, frames):
    with path.open('rb') as movie:
        movie.seek(52)
        assert movie.read(4) == b'RAWI'
        movie.seek(52 + 20 + 19*4)
        assert struct.unpack('<I', movie.read(4))[0] == (0x02010100 if path.name == 'fhd.mlv' else 0x01000201)
        assert struct.unpack('<19i', movie.read(76)) == expected
        movie.seek(52 + 180)
        for frame in frames:
            while True:
                kind, size = struct.unpack('<4sI', movie.read(8))
                if kind == b'VIDF':
                    assert size == frame.stat().st_size + 32
                    movie.read(24)
                    assert movie.read(size - 32) == frame.read_bytes()
                    break
                assert size >= 8
                movie.seek(size - 8, 1)


with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    subprocess.run(["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", port / "check_af.c",
                    "-o", folder / "af"], check=True)
    subprocess.run([folder / "af"], check=True)
    print("AF reassignment, restoration, Canon menu changes and timeout rollback passed")
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-ftrapv',
                    '-I', root / 'src', port / 'check_buffers.c', '-o', folder / 'buffers'], check=True)
    subprocess.run([folder / 'buffers', research / 'LOGS/RAM4.BIN', research / 'LOGS/ROM1.BIN'], check=True)
    # Synthetic index for a real saved frame, with no live USB access.
    frame = folder / 'ch8.raw'
    frame.write_bytes((logs / 'fhd-ch8/ch8-1.bin').read_bytes())
    index = dict(sequence=1, timestamp_us=0, delta_us=0, estimated_skips=0,
                 copy_us=0, sha256=hashlib.sha256(frame.read_bytes()).hexdigest())
    stream.index_path(frame).write_text(json.dumps(stream.FORMAT) + '\n' + json.dumps(index))
    stream.export_mlv(frame, folder / 'fhd.mlv')
    check_movie(folder / 'fhd.mlv', [frame])
    burst = logs / 'burst'
    frames = [burst / 'frame1.raw', burst / 'frame2.raw']
    pepper.wrap_burst(burst / 'result.json', frames, folder / '4k.mlv', pepper.DEFAULT_CFA, 512, 4095)
    check_movie(folder / '4k.mlv', frames)
print('Compiled 5D4 D65 calibration and both MLV exports passed with identical frame bytes')
