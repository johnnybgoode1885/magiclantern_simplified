set -eu
cd "$(dirname "$0")"
make >build/make.log
gcc -O2 -fno-builtin test.c -o build/test
build/test
arm-none-eabi-gcc -O2 -fno-builtin -march=armv7-r -nostdlib -Wl,-e,_start,-Ttext=0x10000000 test.c -o build/test-arm
qemu-arm -cpu cortex-r5 build/test-arm
d=${RESEARCH_5D4:?set RESEARCH_5D4 to an absolute path}/handoff/fork-take-2026-12-15-$1
mkdir "$d"
cp Makefile body.c test.c plan.h build/rawprobe.mo run_connected.py README.txt "$d"
cd "$d"
sha256sum * >SHA256SUMS
