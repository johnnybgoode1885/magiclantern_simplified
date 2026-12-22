"""Exercise ARM interworking with the target's TCC and QEMU virt.

Use --package to audit linked ARM calls to Thumb core symbols in a 5D4 ZIP.
PASS/FAIL/SKIP reporting follows 70D 302806f5fb analyze_hw_test.py.
"""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
TCC = ROOT / 'tcc'


def run_guest(tmp, qemu):
    # Include TCC's real allocation and copy passes while stubbing only the
    # compiler/linker setup, using pre-resolved symbols in synthetic sections.
    module = (ROOT / 'src/module.c').read_text()
    a = module.index('int32_t size = tcc_relocate(state, NULL);')
    (tmp / 'allocation.inc').write_text(module[a:module.index('#else', a)])
    src = (TCC / 'tccrun.c').read_text()
    start = src.index('/* Run-time alignment of an allocated section')
    body = src.index('static int tcc_relocate_ex(TCCState *s1, void *ptr)\n{', start)
    (tmp / 'runtime.inc').write_text(src[start:src.index('\n}', body)+2])
    elf = tmp / 'test.elf'
    subprocess.run(['arm-none-eabi-gcc', '-Os', '-mcpu=cortex-a15', '-marm',
                    '-ffreestanding', '-nostdlib', '-fno-strict-aliasing',
                    '-ffunction-sections', '-fdata-sections',
                    '-Wl,--gc-sections,-e,_start,-Ttext=0x40010000',
                    '-DTCC_TARGET_ARM', '-DWITHOUT_LIBTCC', '-I', tmp, '-I', TCC,
                    HERE / 'tests/arm_relocation.c', '-lgcc', '-o', elf], check=True)
    result = subprocess.run([qemu, '-M', 'virt', '-cpu', 'cortex-a15', '-m', '128M',
                             '-nodefaults', '-display', 'none', '-semihosting',
                             '-kernel', elf], capture_output=True, timeout=15)
    log = (result.stdout + result.stderr).decode(errors='replace')
    if result.returncode or 'PASS executed' not in log:
        raise RuntimeError(f'guest exit {result.returncode}\n{log[-512:]}')
    print('[HW_TEST] ARM relocation: PASS', log[log.index('PASS executed')+5:].splitlines()[0])


def audit(package, tmp):
    # Read ELF32 section records directly. The two placements are models.
    # Compute reach for each module's .text in isolation, not a heap forecast.
    count = sites = possible = 0
    cases = []
    with ZipFile(package) as z:
        symbols = {name: int(addr,16) for addr, name in
                   (line.split() for line in z.read('ML/modules/5D4_133.sym').decode().splitlines() if line.strip())}
        for path in z.namelist():
            if not path.startswith('ML/modules/') or not path.endswith('.mo'):
                continue
            count += 1
            data = z.read(path)
            if data[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<H',data,18)[0] != 40:
                raise ValueError(f'unexpected module format {path}')
            offset = struct.unpack_from('<I',data,32)[0]
            size, num = struct.unpack_from('<HH',data,46)
            sections = [struct.unpack_from('<10I',data,offset+i*size) for i in range(num)]
            for sec in sections:
                if sec[1] != 9:  # SHT_REL
                    continue
                tab, text = sections[sec[6]], sections[sec[7]]
                strings = sections[tab[6]]
                for pos in range(sec[4],sec[4]+sec[5],8):
                    off, info = struct.unpack_from('<II',data,pos)
                    kind = info & 255
                    if kind not in (1,27,28,29):
                        continue
                    possible += 1
                    name, _, _, _, _, index = struct.unpack_from('<IIIBBH',data,tab[4]+16*(info>>8))
                    if index or kind != 28:
                        continue
                    name = data[strings[4]+name:].split(b'\0',1)[0].decode()
                    target = symbols.get(name,0)
                    if not target & 1:
                        continue
                    word = struct.unpack_from('<I',data,text[4]+off)[0]
                    if word & 0xff000000 != 0xeb000000:
                        raise ValueError(f'unexpected ARM call opcode {word:x} in {path}')
                    addend = ((word & 0xffffff) ^ 0x800000) - 0x800000
                    sites += 1
                    for base in (0x01000000,0x06000000):
                        delta = (target & ~1) + addend*4 - (base + off)
                        mode = 'BLX' if -(1<<25) <= delta < 1<<25 else 'veneer'
                        address = base + off
                        expected = 0xfa000000 | ((delta & 2) << 23) | ((delta >> 2) & 0xffffff)
                        cases.append(f'{{ uint32_t w={word:#x}u, dst=arm_branch_target(w,{target:#x}u);')
                        cases.append(f'CHECK(dst=={(target + addend*4 + 8) & 0xffffffff:#x}u);')
                        cases.append(f'CHECK(arm_branch_encode(&w,{address:#x}u,dst,1)=={int(mode=="BLX")});')
                        cases.append(f'CHECK(w=={(expected if mode=="BLX" else word):#x}u);}}')
                        print(f'{path}+{off:#x} {name} {target:#x} base={base:#x} {mode}')
    if not count:
        raise ValueError('no modules')
    print(f'[HW_TEST] module scan: PASS {count} modules, {possible} ARM sites, {possible*8} bytes upper bound')
    print('[HW_TEST] core Thumb calls:', f'PASS {sites} modeled' if sites else 'SKIP none in package')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-arm')
    parser.add_argument('--package', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as name:
        tmp = Path(name)
        (tmp / "sites.inc").touch()
        if args.package:
            audit(args.package, tmp)
        else:
            print('[HW_TEST] module scan: SKIP no package supplied')
        run_guest(tmp, args.qemu)


if __name__ == '__main__':
    try:
        main()
    except Exception as e:
        print('[HW_TEST] loader: FAIL', e)
        raise SystemExit(1)
