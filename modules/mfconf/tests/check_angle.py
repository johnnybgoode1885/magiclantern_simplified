"""Use the real Canon shutter table for host and optional ARM checks."""
from pathlib import Path
import argparse
import os
import re
import subprocess
import tempfile

tests = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument('--arm', action='store_true')
parser.add_argument('--sanitize', action='store_true')
args = parser.parse_args()
source = (tests.parents[2] / 'src/lens.c').read_text()
table = re.search(r'const uint16_t values_shutter\[SHUTTER_ARRAY_LEN\]\s*=\s*({[^}]+});', source)
if not table:
    raise SystemExit('Missing shutter table')

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    (work / 'labels.inc').write_text('static const uint16_t values_shutter[]=' + table[1] + ';\n')
    exe = str(work / 'angle')
    common = ['-std=c11', '-Wall', '-Wextra', '-Werror', '-O2', '-I', tmp,
              str(tests / 'angle_test.c'), '-o', exe]
    flags = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if args.sanitize else []
    subprocess.run([os.environ.get('CC', 'cc'), *flags, *common], check=True)
    subprocess.run([exe], check=True)
    if args.arm:
        subprocess.run(['arm-none-eabi-gcc', '-mcpu=cortex-r4', '-marm', '-mfloat-abi=soft',
                        '--specs=rdimon.specs', *common], check=True)
        subprocess.run(['qemu-arm', '-cpu', 'cortex-r5', exe], check=True)
