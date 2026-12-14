#!/bin/sh
# Run from any working directory. No USB access or privileged host operations.
set -eu
cd "$(dirname "$0")/../../.."
out="$(mktemp -d)"
trap 'rm -f "$out/test" "$out/arm" "$out/disk"; rmdir "$out"' EXIT
tests=modules/usbstor/tests
core=modules/usbstor/msc/bot.c
cc -O2 -Wall -Wextra -Werror tools/5d4_usbdisk.c "$core" -o "$out/disk"
clang -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror "$tests/test_bot.c" "$core" -o "$out/test"
ASAN_OPTIONS=detect_leaks=0 "$out/test"
echo 'BOT host ASan/UBSan passed'
arm-none-eabi-gcc -O2 -ffreestanding -static -nostdlib -march=armv5te -DBOT_TEST_ARM \
    "$tests/test_bot.c" "$core" -lc -lgcc -o "$out/arm"
qemu-arm "$out/arm"
echo 'BOT ARMv5TE under qemu-arm passed'
python3 -B "$tests/card.py"
python3 modules/usbplus/tests/storage.py
if [ "${1:-}" = "--guest" ] || [ "${1:-}" = "--guest-fuse" ]; then
    python3 "$tests/qemu_disk.py" "$1"
fi
