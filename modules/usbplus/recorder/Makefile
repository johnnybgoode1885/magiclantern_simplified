# Paired opt-in version. Never overwrite the ordinary recorder or its objects.
MODULE_NAME = mlv_lite
MODULE_OBJS = $(BUILD_DIR)/mlv_lite.o $(BUILD_DIR)/mlv.o $(BUILD_DIR)/lossless.o \
              $(BUILD_DIR)/jp_recorder.o $(BUILD_DIR)/mlv_lite_5d4.o
MODULE_CFLAGS += -DMLV_5D4_RECORDER -DUSB_LJ_MIRROR
vpath %.c ../../raw_video/mlv_lite:../../raw_video/mlv_rec:../../silent
TOP_DIR = ../../..
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
