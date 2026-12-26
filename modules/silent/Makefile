# define the module name - make sure name is max 8 characters
MODULE_NAME = silent
MODULE_OBJS = $(BUILD_DIR)/silent.o $(BUILD_DIR)/lossless.o $(BUILD_DIR)/hdrplus_photo_5d4.o
TOP_DIR = ../..

# Keep the 5D4 decoder and ARMv7-R inner loops out of the generic module.
ifeq ($(SILENT_5D4),1)
ifneq ($(BUILD_DIR),build_5d4)
$(error SILENT_5D4=1 requires BUILD_DIR=build_5d4)
endif
MODULE_OBJS = $(BUILD_DIR)/silent_5d4.o $(BUILD_DIR)/hdrplus_photo_5d4.o $(BUILD_DIR)/hdrplus_burst_5d4.o
MODULE_CFLAGS += -DSILENT_5D4
endif

# include modules environment
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

ifeq ($(SILENT_5D4),1)
$(BUILD_DIR)/hdrplus_burst_5d4.o: private MODULE_ARCH = armv7-r
$(BUILD_DIR)/hdrplus_burst_5d4.o: private CFLAGS += -Iburst -I$(BUILD_DIR) -O2
$(BUILD_DIR)/hdrplus_burst_5d4.o: $(BUILD_DIR)/hdrplus_loops.h
$(BUILD_DIR)/hdrplus_loops.h: burst/hdrplus_loops.py | $(BUILD_DIR)
	python3 $< > $@.tmp
	$(MV) $@.tmp $@
endif
