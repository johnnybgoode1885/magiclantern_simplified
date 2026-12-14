rawprobe.mo: ehci.c Makefile
	arm-none-eabi-gcc -Os -ffreestanding -march=armv7-r -mword-relocations -Wall -Wextra -Werror -c ehci.c -o ehci.o
	arm-none-eabi-ld -r ehci.o -o rawprobe.mo
test: ehci.c test.c
	cc -std=c11 -O2 -Wall -Wextra -Werror test.c -o test
	./test
.PHONY: test
