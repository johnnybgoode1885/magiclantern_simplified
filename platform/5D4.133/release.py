"""Build a 5D4 release from the Git index in isolation. Never pass ROM to make."""
import hashlib
import os
import re
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

from check_foundation import ROM_HASH, read_dump

ROOT = Path(__file__).resolve().parents[2]
PORT = Path('platform/5D4.133')

# Some constants in the port also occur in the 1.3.3 image. Scope each
# exception to its consumer and exact 16-aligned window starts (inclusive).
JPEG = [(0xb1a2f0, 0xb1a360), (0xb1a3b0, 0xb1a3f0), (0xb1a410, 0xb1a410),
        (0xdf16b0, 0xdf1710), (0xdf1760, 0xdf17c0), (0xe12ee0, 0xe12f40),
        (0xe12fc0, 0xe13020), (0xe40190, 0xe40190), (0xe8aa50, 0xe8aab0),
        (0xe8ab00, 0xe8ab60)]
SHARED = {
    # Upper/lowercase alphabet in the public MD5 test vector.
    'modules/dev_tools/edmac/md5.c': [(0xb47450, 0xb47450), (0xb2e780, 0xb2e780),
                                      (0xb4bd60, 0xb4bd60)],
    # Standard C library alphabets, calendar tables and consecutive offsets.
    'src/libs/dietlib-0.33-none-eabi-Os/dietlibc.a': [(0xb47450, 0xb47450), (0xbad650, 0xbad650)],
    'src/libs/arm-none-eabi-O3/libc.a': [
        (0xb2d040, 0xb2d040), (0xb47450, 0xb47450), (0xb4e040, 0xb4e040),
        (0xb4e080, 0xb4e090), (0xb4e2e0, 0xb4e2e0), (0xb4e320, 0xb4e350),
        (0xb4fd20, 0xb4fd40), (0xb8b8e0, 0xb8b910), (0xba3ab0, 0xba3ab0),
        (0xbad650, 0xbad650), (0xddad10, 0xddae50), (0xde4050, 0xde4100)],
    'ML/modules/filmlook.mo': JPEG,
    'ML/modules/silent.mo': JPEG,
    'ML/modules/mcpusb.mo': [(0xb40900, 0xb409c0), (0xf1e8e0, 0xf1e9b0)],  # SHA-256 constants
    'ML/modules/deflick.mo': [(0xb5ac00, 0xb5ac00), (0xed4f30, 0xed4f30),
                               (0xed9b70, 0xed9b80)],  # RDF namespace
    'autoexec.bin': [
        (0xa7a540, 0xa7a560), (0xa7a5a0, 0xa7a5c0),  # EDMAC register addresses
        (0xb89770, 0xb897e0),  # audio thresholds
        (0xddae10, 0xddae20), (0xe112b0, 0xe11310),  # consecutive indices
        (0x1d6ab20, 0x1d6ab20)],  # menu icon format
}


# Detect short instruction signatures and tables hidden by source encodings.
# Only compare complete literal runs, never individual addresses or opcodes.
HEX_STRING = re.compile(rb"""['"]([a-fA-F0-9]{16,})['"]""")
NUMBERS = re.compile(rb'(?<![\w.])(?:0[xX][\da-fA-F]+|\d+)[uUlL]*(?:\s*,\s*(?:0[xX][\da-fA-F]+|\d+)[uUlL]*\b){3,}')
NUMBER = re.compile(rb'0[xX][\da-fA-F]+|\d+')


# SHA-256 prefixes of independently sourced data. Match both file and
# exact run so a new signature elsewhere in the same file still fails.
SHARED_LITERALS = {
    # Upstream prime sieve, compiler test and audio levels.
    'modules/io_crypt/bigdigits.c': {'efb385a89940b32e'},
    'modules/io_crypt/crypt_rsa.c': {'efb385a89940b32e'},
    'tcc/tests/tcctest.c': {'8ae9a0f68c2e7c51'},
    'modules/tcc/tests/tcctest.c': {'8ae9a0f68c2e7c51'},
    'src/audio-common.c': {'53214e873ad6b422'},
    # SHA-256 round constants.
    'modules/mcp_usb/sha256.c': {'74ef7306e7452d68'},
    'modules/raw_video/mlv_rec/lzma/Sha256.c': {'74ef7306e7452d68'},
    # JPEG Annex K and zigzag ordering.
    'modules/silent/burst/hdrplus_jpeg.h': {
        '02e0a00bdda52072', 'ac0e12e2a1868c7d', '532a0dcc2bd0e0c8',
        '4969c87c7f60da43', '4d4026641bca83ea', '477a41fa6d9fd843'},
    'modules/usbraw4/tests/wide_research.py': {'4dcfabbe5224f59e', '4e2497017ec6f2bc'},
    # USB still-image class and synthetic movie property inputs.
    'modules/usbplus/tests/ptp_guest.py': {'2fb0b607627d79ec'},
    'modules/mcp_usb/platform_host.c': {'f533c6581bfede44'},
    'modules/mcp_usb/tests/test_core.c': {'f533c6581bfede44', 'd6b0e771b7574b8a'},
}


def encoded_runs(data):
    for match in HEX_STRING.finditer(data):
        if len(match[1]) % 2 == 0 and match[1].lower() != b'0123456789abcdef':
            yield bytes.fromhex(match[1].decode())
    for match in NUMBERS.finditer(data):
        numbers = [int(n, 16 if n.lower().startswith(b'0x') else 10)
                   for n in NUMBER.findall(match[0])]
        # Ignore simple counters and bit flags.
        if any(all(b == f(a) for a, b in zip(numbers, numbers[1:]))
               for f in (lambda n: n+1, lambda n: n*2)):
            continue
        for width in (1, 2, 4):
            if len(numbers)*width >= 8 and max(numbers) < 1 << (width*8):
                yield b''.join(n.to_bytes(width, 'little') for n in numbers)


def check_literals(source, rom):
    candidates = {}
    with ZipFile(source) as z:
        for name in z.namelist():
            if Path(name).suffix.lower() not in {'.c', '.h', '.s', '.py'}:
                continue
            for run in encoded_runs(z.read(name)):
                if len(set(run)) >= 6:
                    candidates.setdefault(run[:8], set()).add((name, run))
    if not candidates:
        return
    for offset in range(len(rom)-7):
        for name, run in candidates.get(rom[offset:offset+8], ()):
            if (rom.startswith(run, offset) and
                    hashlib.sha256(run).hexdigest()[:16] not in SHARED_LITERALS.get(name, ())):
                raise ValueError(f'Encoded ROM match in {name}, {len(run)} bytes at ROM offset {offset:#x}')


def audit(card, rom, source=None):
    blocks = {}
    for i in range(0, len(rom) - 47, 16):
        block = rom[i:i+48]
        if len(set(block)) >= 12:
            blocks[block] = i
    if source is not None:
        check_archive(source, blocks)
        check_literals(source, rom)
    check_archive(card, blocks)


def check_archive(path, blocks):
    with ZipFile(path) as z:
        for name in z.namelist():
            payload = z.read(name)
            allowed = SHARED.get(name, ())
            for pos in range(len(payload) - 47):
                offset = blocks.get(payload[pos:pos+48])
                if offset is not None and not any(lo <= offset <= hi for lo, hi in allowed):
                    raise ValueError(f'Unexpected ROM match in {name} at {pos:#x}, ROM offset {offset:#x}')


def research_module(path):
    return (len(path.parts) > 1 and path.parts[0] == 'modules' and
            (path.parts[1].endswith('probe') or path.parts[1] in {
                'crop_exp', 'crop_log', 'hfrlog', 'dprawlog', 'usbhclk',
                'photograin_menu', 'photograin_write', 'mcphello'}))


def export(folder):
    # No working tree, ignored inputs, old objects or other cameras' installers.
    files = subprocess.check_output([
        'git', 'ls-files', '-z', '--', 'COPYING', 'Makefile.globals', 'build_tools',
        'tools/rawbench*', 'include', 'data', 'doc/README.user', 'modules', 'platform/*.py', 'platform/Makefile',
        str(PORT), 'scripts', 'src', 'tcc'
    ], cwd=ROOT).split(b'\0')
    files = [p for p in files if p and (not p.startswith(b'platform/') or
             p.count(b'/') == 1 or p.startswith(b'platform/5D4.133/'))]
    # Omit unused library variants for other architectures and PIC builds.
    files = [p for p in files if not p.startswith(b'src/libs/arm-') or
             p.startswith(b'src/libs/arm-none-eabi-O3/')]
    for name in files:
        path = Path(os.fsdecode(name))
        if (research_module(path) or path.suffix.lower() in {'.fir', '.bin', '.rom', '.mo', '.o', '.zip'} or
                'build' in path.parts or path.name in {'h264_depth_blob_5d4.h', 'h4k_blob.h', 'usb_masks.h'}):
            raise ValueError(f'Unexpected release input {path}')
    subprocess.run(['git', 'checkout-index', '-z', '--stdin', '--prefix=' + str(folder) + '/'],
                   input=b'\0'.join(files) + b'\0', cwd=ROOT, check=True)
    for name in files:
        path = folder / os.fsdecode(name)
        if path.is_symlink() or not path.is_file():
            raise ValueError(f'Expected regular source file {path.name}')
        yield path


def main():
    if not os.environ.get('ML_5D4_ROM'):
        raise SystemExit('Set ML_5D4_ROM to the reference 1.3.3 ROM for final inspection only')
    rom = read_dump(Path(os.environ['ML_5D4_ROM']), ROM_HASH)
    build = ROOT / PORT / 'build'
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='ml-release-') as tmp:
        folder = Path(tmp)
        source = folder / 'source'
        with ZipFile(folder / 'source.zip', 'w', ZIP_DEFLATED) as z:
            for path in export(source):
                z.write(path, path.relative_to(source))
        env = {'PATH': os.environ['PATH'], 'HOME': tmp, 'LC_ALL': 'C.UTF-8', 'ML_RELEASE_5D4': '1'}
        subprocess.run(['python3', '-B', 'modules/filmlook/tests/test_pack.py'],
                       cwd=source, env=env, check=True)
        subprocess.run(['python3', '-B', PORT / 'test_release.py'],
                       cwd=source, env=env, check=True)
        subprocess.run(['make', '-j8'], cwd=source / PORT, env=env, check=True)
        subprocess.run(['python3', '-B', '-m', 'unittest', 'test_foundation'],
                       cwd=source / PORT, env=env, check=True)
        card = source / PORT / 'build/magiclantern.zip'
        audit(card, rom, folder / 'source.zip')
        with tempfile.TemporaryDirectory(dir=build) as out:
            bundle = Path(out) / '5D4-release.zip'
            with ZipFile(bundle, 'w') as z:
                z.write(card, 'magiclantern.zip')
                z.write(folder / 'source.zip', 'source.zip')
            bundle.replace(build / bundle.name)


if __name__ == '__main__':
    main()
