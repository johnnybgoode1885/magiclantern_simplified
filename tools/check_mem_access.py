"""Inventory firmware C MEM call sites and exercise the guarded word lvalue."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# Discard comments and strings but retain line numbers for the inventory.
IGNORED = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')
CALL = re.compile(r'\bMEM\s*\(')
LITERAL = re.compile(r'(0[xX][0-9a-fA-F]+|[1-9][0-9]*|0)[uUlL]*')


def audit(verbose):
    extensions = ['c', 'h', 'cc', 'cpp', 'cxx', 'hpp', 'inc', 's', 'S', 'inl', 'asm']
    files = subprocess.check_output(['git', 'ls-files', '-z', '-c', '-o', '--exclude-standard',
                                     '--', *['*.' + ext for ext in extensions]], cwd=ROOT)
    literal = remaining = 0
    expressions = []
    for filename in os.fsdecode(files).split('\0'):
        if not filename:
            continue
        path = ROOT / filename
        if not path.is_file():
            continue
        source = IGNORED.sub(lambda m: ' ' + '\n' * m[0].count('\n'), path.read_text(errors='replace'))
        for call in CALL.finditer(source):
            end = call.end()
            depth = 1
            while depth and end < len(source):
                depth += (source[end] == '(') - (source[end] == ')')
                end += 1
            arg = source[call.end():end - 1].strip()
            match = LITERAL.fullmatch(arg)
            location = f'{filename}:{source.count(chr(10), 0, call.start()) + 1}'
            if match:
                literal += 1
                if int(match[1], 0) % 4:
                    raise SystemExit(f'Misaligned literal at {location}')
            else:
                remaining += 1
                expressions.append((filename, location, arg))
            if verbose:
                print(location, arg)
    audit_platforms(expressions)
    print(f'{literal} bare literals aligned; {remaining} other occurrences (including macros and QEMU helper).')


def audit_platforms(expressions):
    # Expand aliases in each port's own consts.h. Only submit pure integer
    # arithmetic to the ARM compiler; peripheral/structure pointers read from
    # RAM cannot be resolved offline. Skip calls belonging to other ports.
    cc = os.environ.get('ARM_CC', 'arm-none-eabi-gcc')
    headers = sorted((ROOT / 'platform').rglob('consts.h'))
    headers = [h for h in headers if 'build' not in h.parts]
    integer = re.compile(r'(?:0[xX][a-fA-F0-9]+[uUlL]*|[0-9]+[uUlL]*|[ ()+*/%<>&^|~-])+')
    verified = set()
    instances = 0
    for header in headers:
        prefix = header.parent.relative_to(ROOT).as_posix() + '/'
        inputs = [f'AUDIT_{i}({arg})' for i, (filename, _, arg) in enumerate(expressions)
                  if not filename.startswith('platform/') or filename.startswith(prefix)]
        proc = subprocess.run([cc, '-E', '-P', '-x', 'c', '-include', header, '-'],
                              input='\n'.join(inputs), text=True, capture_output=True, check=True)
        assertions = []
        for idx, arg in re.findall(r'^AUDIT_(\d+)\((.*)\)$', proc.stdout, re.MULTILINE):
            if integer.fullmatch(arg):
                i = int(idx)
                verified.add(i)
                assertions.append(f'_Static_assert((({arg}) & 3u) == 0, "{expressions[i][1]}");')
        if assertions:
            subprocess.run([cc, '-fsyntax-only', '-std=gnu11', '-x', 'c', '-'],
                           input='\n'.join(assertions), text=True, check=True)
        instances += len(assertions)
    print(f'{len(headers)} consts.h files; {instances} aligned integer expansions '
          f'covering {len(verified)} nonliteral occurrences.')


def test(directory, compiler, standard):
    source = directory / ('test.cpp' if '++' in standard else 'test.c')
    binary = directory / 'test'
    cc = [compiler, '-std=' + standard, '-O2', '-DML_STRICT_MEM', '-I', str(ROOT / 'src')]
    source.write_text('''#include "mem-access.h"
static volatile uint32_t *const example = &MEM(0x1234);
int main(int argc, char **argv) {
    volatile uint32_t words[2] = {1, 2};
    uintptr_t p = (uintptr_t)&words[0] + (argc > 1);
    volatile uint32_t *word = mem_aligned_word(p++);
    if (argc > 1)
        return !(word == 0 && words[0] == 1 && words[1] == 2);
    if (!word) return 1;
    *word += 3;
    MEM((uintptr_t)&words[1]) += 1;
    if (words[1] != 3) return 1;
    return !(words[0] == 4 && p == (uintptr_t)words + 1 && (uintptr_t)example == 0x1234);
}
''')
    subprocess.run([*cc, source, '-o', binary], check=True)
    subprocess.run([binary], check=True)
    subprocess.run([binary, "unaligned"], check=True)
    source.write_text('''#include "mem-access.h"
static inline unsigned load(uintptr_t addr) { return MEM(addr); }
static uint32_t aligned_words[2];
int main(void) { return load((uintptr_t)aligned_words + 1); }
''')
    bad = subprocess.run([*cc, '-c', source, '-o', directory / 'bad.o'], capture_output=True, text=True)
    if bad.returncode == 0 or 'MEM requires a proven aligned word address' not in bad.stderr:
        raise SystemExit('Missing diagnostic for optimizer-folded misaligned address')
    source.write_text('#include "mem-access.h"\nunsigned load(uintptr_t p) { return MEM(p); }\n')
    bad = subprocess.run([*cc, '-c', source, '-o', directory / 'bad.o'], capture_output=True, text=True)
    if bad.returncode == 0 or 'MEM requires a proven aligned word address' not in bad.stderr:
        raise SystemExit('Missing diagnostic for unproved dynamic address')
    source.write_text('#include "mem-access.h"\nunsigned load(uintptr_t p) { if (p & 3) return 0; return MEM(p); }\n')
    subprocess.run([*cc, '-c', source, '-o', directory / 'checked.o'], check=True)
    source.write_text('#include "mem-access.h"\nunsigned bad(void) { return MEM(0x1000 + 2); }\n')
    if subprocess.run([*cc, '-fsyntax-only', source], capture_output=True).returncode == 0:
        raise SystemExit('Compiler accepted misaligned constant')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--list', action='store_true', help='print each firmware source occurrence')
    audit(parser.parse_args().list)
    with tempfile.TemporaryDirectory() as tmp:
        test(Path(tmp), os.environ.get("CC", "cc"), "gnu99")
        test(Path(tmp), os.environ.get("CXX", "g++"), "gnu++11")
    print('Word lvalue, single evaluation, compile-time diagnostics and fallible dynamic access passed.')
