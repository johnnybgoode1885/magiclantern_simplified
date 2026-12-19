ML ?= ../..
CC = arm-none-eabi-gcc
LD = arm-none-eabi-ld
HOST_CC ?= cc
CFLAGS = -Os -nostdlib -march=armv7-r -mlong-calls -mword-relocations \
 -D__ARM__ -DMODULE -DMODULE_NAME=rawprobe -DCONFIG_MAGICLANTERN=1 \
 -I$(ML)/include -I$(ML)/src -Wall -Wextra -Werror -Wno-unused-parameter \
 -Wno-unused-function

.PHONY: all test clean
all: build/rawprobe.mo

build/rawprobe.mo: build/batch.o
	$(LD) -r $< -o $@

build/batch.o: batch.c tap.h row.h long.h Makefile $(ML)/modules/rawusb/rawprobe.h
	mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@

test:
	HOST_CC="$(HOST_CC)" python3 tests/test_probe.py

clean:
	rm -f build/batch.o build/rawprobe.mo
