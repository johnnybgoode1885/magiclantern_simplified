ML ?= ../..
CC = arm-none-eabi-gcc
LD = arm-none-eabi-ld
BUILD_DIR ?= build
CFLAGS = -std=c11 -Os -ffreestanding -mthumb -march=armv7-r -mlong-calls \
 -mword-relocations -Wall -Wextra -Werror

.PHONY: all
all: $(BUILD_DIR)/module_complete

$(BUILD_DIR)/module_complete: $(BUILD_DIR)/rawprobe.mo
	touch $@

$(BUILD_DIR)/rawprobe.mo: $(BUILD_DIR)/hdrpair.o
	$(LD) -r $< -o $@

$(BUILD_DIR)/hdrpair.o: hdrpair.c Makefile
	mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
