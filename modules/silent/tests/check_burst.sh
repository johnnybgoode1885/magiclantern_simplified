#!/bin/sh
# Native and ARM loop equivalence, then threaded loader and cancellation tests.
set -eu
ulimit -c 0
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 burst/hdrplus_loops.py > "$work/hdrplus_loops.h"
cc -O2 -Iburst tests/hdrplus_loops_test.c -o "$work/native"
arm-none-eabi-gcc -O2 -Iburst -I"$work" -mcpu=cortex-r4 -marm -mfloat-abi=soft \
    --specs=rdimon.specs tests/hdrplus_loops_test.c -o "$work/arm"
"$work/native" > "$work/reference"
timeout 120 qemu-arm -cpu cortex-r5 "$work/arm" > "$work/result"
cmp "$work/reference" "$work/result"
echo 'ARM and native merge loops match'
cc -O2 -Iburst tests/hdrplus_capture_test.c -o "$work/capture"
"$work/capture"
arm-none-eabi-gcc -O2 -Iburst -mcpu=cortex-r4 -marm -mfloat-abi=soft \
    --specs=rdimon.specs tests/hdrplus_capture_test.c -o "$work/capture-arm"
timeout 30 qemu-arm -cpu cortex-r5 "$work/capture-arm"
cc -O2 -Wall -Wextra -Wno-unused-function tests/hdrplus_electronic.c -o "$work/electronic"
"$work/electronic"
cc -O2 -Iburst tests/hdrplus_release_test.c -o "$work/release"
"$work/release"
arm-none-eabi-gcc -O2 -Wall -Wextra -mcpu=cortex-r4 -marm -mfloat-abi=soft \
    --specs=rdimon.specs tests/hdrplus_night_log_test.c -o "$work/log-arm"
timeout 30 qemu-arm -cpu cortex-r5 "$work/log-arm"
cc -O2 -Iburst tests/hdrplus_srm_test.c -o "$work/srm"
"$work/srm"
cc -O2 -Iburst -pthread tests/hdrplus_loader_test.c -o "$work/loader"
timeout 180 "$work/loader"
