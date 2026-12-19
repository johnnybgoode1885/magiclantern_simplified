MODULE_NAME = rawprobe
MODULE_OBJS = $(BUILD_DIR)/body.o
TOP_DIR = ../..

ifeq ($(DIRECT_RAW),1)
ifneq ($(origin BUILD_DIR),command line)
$(error Supply a dedicated BUILD_DIR for the direct RAW bridge)
endif
MODULE_OBJS = $(BUILD_DIR)/direct.o
endif
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
