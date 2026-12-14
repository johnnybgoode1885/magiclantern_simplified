CC = arm-none-eabi-gcc
LD = arm-none-eabi-ld
CFLAGS = -Os -ffreestanding -march=armv7-r -mword-relocations -Wall -Wextra -Werror
all: rawprobe.mo opt-in/rawprobe.mo
rawprobe.mo: usbhost.c sample.h Makefile
	$(CC) $(CFLAGS) -c $< -o usbhost.o
	$(LD) -r usbhost.o -o $@
opt-in/rawprobe.mo: usbhost.c sample.h Makefile
	mkdir -p opt-in
	$(CC) $(CFLAGS) -DACTIVE_MASKS -c $< -o opt-in/usbhost.o
	$(LD) -r opt-in/usbhost.o -o $@
