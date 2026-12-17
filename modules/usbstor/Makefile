# Card filesystem over the existing PTP connection.
MODULE_NAME = usbstor
MODULE_OBJS = $(BUILD_DIR)/usbstor.o
TOP_DIR = ../..

include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

include ../ptp_stack.mk
