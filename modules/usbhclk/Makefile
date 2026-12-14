MODULE_NAME = usbhclk
MODULE_OBJS = $(BUILD_DIR)/usbhclk.o
TOP_DIR = ../..

include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
$(BUILD_DIR)/usbhclk.o: CFLAGS += -march=armv7-r -mword-relocations
