# Read-only sensor-board EEPROM dump, loaded through rawusb --reload-probe
# (the loader requires the file name rawprobe.mo).
MODULE_NAME = rawprobe
MODULE_OBJS = $(BUILD_DIR)/eepprobe.o
TOP_DIR = ../..

include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
