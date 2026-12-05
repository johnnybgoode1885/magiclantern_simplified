# H.264 encoder input probe, loaded as rawprobe.mo by rawusb (--reload-probe).
# Optional: make CFLAGS_EXTRA=-DENCPROBE_SAVE      (save one encoder frame to the card)
#           make CFLAGS_EXTRA=-DENCPROBE_4K_CODEC=N (experimental: set the 4K codec field to N)
MODULE_NAME = rawprobe
MODULE_OBJS = $(BUILD_DIR)/encprobe.o
TOP_DIR = ../..

include $(TOP_DIR)/modules/Makefile
CFLAGS += $(CFLAGS_EXTRA)
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
