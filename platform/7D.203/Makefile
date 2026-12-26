#Makefile for 7D

MODEL = 7D
FW_VERSION = 203

TOP_DIR = ../..

AUTOEXEC_BASE = 0x800000
FIR_BASE = 0x800120

CANON_FIR = 7D000203.FIR
MAIN_FIRMWARE_ADDR = 0xFF010000
PLATFORM_ARCH = armv5te

# DryOSmemory map
# RESTARTSTART is selected to be just above the end of the bss
#
RESTARTSTART    = 0x1F800100
ML_BOOT_OBJ     = boot-d45-ch.o

ML_SRC_EXTRA_OBJS = \
	$(BUILD_DIR)/ml_rpc.o \
	$(BUILD_DIR)/video_hacks.o \
	$(BUILD_DIR)/ptpbuf.o \
	$(BUILD_DIR)/afma.o

include ../Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/cam_complete
