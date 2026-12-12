ML ?= ../..
CC = arm-none-eabi-gcc
LD = arm-none-eabi-ld
CFLAGS = -Os -nostdlib -march=armv7-r -mlong-calls -mword-relocations \
 -D__ARM__ -DMODULE -DMODULE_NAME=rawprobe -DCONFIG_MAGICLANTERN=1 \
 -I$(ML)/include -I$(ML)/src -Wall -Wextra -Werror \
 -Wno-unused-parameter -Wno-unused-function

.PHONY: all
all: rawprobe.mo

rawprobe.mo: smash_wide.o
	$(LD) -r $< -o $@

smash_wide.o: smash_wide.c Makefile
	$(CC) $(CFLAGS) -c $< -o $@
