# define the module name - make sure name is max 8 characters
MODULE_NAME = silent
MODULE_OBJS = $(BUILD_DIR)/silent.o $(BUILD_DIR)/lossless.o $(BUILD_DIR)/hdrplus_photo_5d4.o
TOP_DIR = ../..

# Keep the 5D4 decoder and ARMv7-R inner loops out of the generic module.
ifeq ($(SILENT_5D4),1)
ifneq ($(BUILD_DIR),build_5d4)
$(error SILENT_5D4=1 requires BUILD_DIR=build_5d4)
endif
MODULE_OBJS = $(BUILD_DIR)/silent_5d4.o $(BUILD_DIR)/hdrplus_photo_5d4.o $(BUILD_DIR)/hdrplus_burst_5d4.o $(BUILD_DIR)/night_engine.o
MODULE_CFLAGS += -DSILENT_5D4
endif

# include modules environment
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

ifeq ($(SILENT_5D4),1)
$(BUILD_DIR)/hdrplus_burst_5d4.o: private MODULE_ARCH = armv7-r
$(BUILD_DIR)/hdrplus_burst_5d4.o: private CFLAGS += -Iburst -I$(BUILD_DIR) -O2
$(BUILD_DIR)/hdrplus_burst_5d4.o: $(BUILD_DIR)/hdrplus_loops.h $(wildcard burst/*.h burst/electronic/night_api.h)
# Keep the capture hooks and their resettable state in one relocatable object.
NIGHT_CFLAGS = -Os -march=armv7-r -mlong-calls -mword-relocations -D__ARM__ -DMODULE -DCONFIG_MAGICLANTERN=1 \
 -I$(TOP_DIR)/include -isystem $(TOP_DIR)/src -Wall -Wextra
$(BUILD_DIR)/night_engine.o: Makefile $(wildcard burst/electronic/*) | $(BUILD_DIR)
	$(CC) $(NIGHT_CFLAGS) -c burst/electronic/capture.c -o $(BUILD_DIR)/night_engine.tmp
	$(LD) -r -T burst/electronic/series.ld $(BUILD_DIR)/night_engine.tmp -o $@
	$(OBJCOPY) --keep-global-symbol=night_frames --keep-global-symbol=night_frames_state --keep-global-symbol=night_step $@

$(BUILD_DIR)/hdrplus_loops.h: burst/hdrplus_loops.py | $(BUILD_DIR)
	python3 $< > $@.tmp
	$(MV) $@.tmp $@
endif
