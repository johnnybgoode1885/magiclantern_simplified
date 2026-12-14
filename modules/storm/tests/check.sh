#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
make
cc -std=c11 -O2 -Wall -Werror tests/replay.c -o build/test-host
python3 -B tests/export.py
arm-none-eabi-gcc -O2 -ffreestanding -nostdlib -mcpu=cortex-a9 -marm -DARM_REPLAY -Wl,-e,_start tests/replay.c -o build/test-arm -lgcc
qemu-arm build/test-arm
echo 'PASS ARM and native: SET, lightning, wrap, frozen order, timing, failure/release paths'
