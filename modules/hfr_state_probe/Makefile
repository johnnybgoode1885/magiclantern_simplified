ML ?= $(if $(wildcard ../../src/dryos.h),../..,../../../magiclantern_simplified)
CC = arm-none-eabi-gcc
LD = arm-none-eabi-ld
CFLAGS = -Os -nostdlib -march=armv7-r -mlong-calls -mword-relocations \
 -D__ARM__ -DMODULE -DMODULE_NAME=rawprobe -DCONFIG_MAGICLANTERN=1 \
 -I$(ML)/include -I$(ML)/src -Wall -Wextra -Werror \
 -Wno-unused-parameter -Wno-unused-function

.PHONY: all
all: rawprobe.mo

state.o: state.c Makefile
	$(CC) $(CFLAGS) -c $< -o $@

rawprobe.mo: state.o
	$(LD) -r $< -o $@
