MODULE_NAME = filmlook
MODULE_OBJS = $(BUILD_DIR)/filmlook.o $(BUILD_DIR)/darkroom.o
TOP_DIR = ../..
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

$(BUILD_DIR)/darkroom.o: private MODULE_ARCH = armv7-r
$(BUILD_DIR)/darkroom.o: private CFLAGS += -O2
