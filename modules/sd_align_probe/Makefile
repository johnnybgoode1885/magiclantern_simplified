all:
	arm-none-eabi-gcc -Os -nostdlib -ffreestanding -fno-builtin -fno-merge-constants -march=armv7-r -marm -mlong-calls -mword-relocations -Wall -Wextra -Werror -c align.c -o rawprobe.mo
	gcc -O2 test.c -o test
	./test
	arm-none-eabi-gcc -O2 -march=armv7-r -nostdlib -Wl,-e,_start,-Ttext=0x10000000 test.c -o test-arm
	qemu-arm -cpu cortex-r5 test-arm
