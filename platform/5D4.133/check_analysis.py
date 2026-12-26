"""Verify GCC reports for the 5D4 core and the modules being packaged."""
from pathlib import Path
import re
import sys

PORT = Path(__file__).resolve().parent
MODULES = PORT.parents[1] / 'modules'
# These objects contain intentional stops in startup/fatal error paths.
STOPS = {'boot-d678', 'disp_direct', 'reboot', 'chdk-dng', 'lua', 'ml-lua-shim'}


def objects(core=()):
    if core:
        yield from (PORT / path for path in core)
    else:
        yield from (d.with_suffix('.o') for d in (PORT / 'build').glob('*.d'))
    yield from (PORT / 'build/tcc').glob('*.o')
    yield from module_objects()


def module_products():
    products = {}
    for line in (PORT / 'modules.included').read_text().splitlines():
        name = line.partition('#')[0].strip()
        if name:
            folder = MODULES / name
            if not folder.is_dir():
                folder = MODULES / 'raw_video' / name
            products[name] = folder / 'build' / (name + '.mo')
    for rel in (PORT / 'modules.5d4').read_text().split():
        path = MODULES / rel
        if path.stem in products:
            sys.exit(f'Duplicate module {path.stem}')
        products[path.stem] = path
    return products


def module_objects():
    for name, product in module_products().items():
        sources = list(product.parent.rglob('*.d'))
        if not sources:
            sys.exit(f'No analyzed objects found for {name}')
        yield from (source.with_suffix('.o') for source in sources)


def intentional_stop(obj, line):
    # Match only existing unconditional fatal stops. A warning in a
    # conditional loop in the same translation unit must still fail.
    if obj.stem not in STOPS or '[-Wanalyzer-infinite-loop]' not in line:
        return False
    location = re.match(r'^(.+\.c):(\d+):\d+: warning:', line)
    if not location:
        return False
    build = next(parent for parent in obj.parents if parent.name == 'build')
    source = build.parent / location[1]
    lines = source.read_text(errors='replace').splitlines()
    number = int(location[2])
    return 0 < number <= len(lines) and lines[number-1].strip().startswith('while(1)')


def check():
    checked = limits = stops = 0
    errors = []
    for obj in sorted(set(objects(sys.argv[1:]))):
        if obj.parent == PORT / 'build' and obj.stem in {'entry', 'stubs', 'strlen', 'strcmp'}:
            continue  # assembly or prebuilt library member
        if obj.parent == PORT / 'build/tcc' and obj.stem in {'libtccx', 'libtcctmp'}:
            continue  # partial links
        report = obj.with_suffix('.analyzer.log')
        if not obj.exists() or not report.exists():
            errors.append(f'Missing object or report for {obj}')
            continue
        checked += 1
        for line in report.read_text(errors='replace').splitlines():
            if 'warning:' not in line or '[-Wanalyzer-' not in line:
                continue
            if 'too-complex]' in line:
                limits += 1
            elif intentional_stop(obj, line):
                stops += 1
            else:
                errors.append(f'{report}: {line}')
    summary = (f'5D4 analysis checked {checked} objects, {len(errors)} errors, '
               f'{stops} stop-loop warnings, {limits} search-limit notices')
    (PORT / 'build/analysis.txt').write_text(summary + '\n' + ''.join(e+'\n' for e in errors))
    print(summary)
    if errors:
        sys.exit('\n'.join(errors))


if __name__ == '__main__':
    check()
