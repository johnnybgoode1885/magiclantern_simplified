# Alternative rawusb.mo. Keep the regular build and its output intact.
MODULE_NAME = rawusb
MODULE_OBJS = $(BUILD_DIR)/rawusb.o $(BUILD_DIR)/usbstor.o
MODULE_CFLAGS += -DUSB_COMBINED
vpath %.c ../rawusb:../usbstor
TOP_DIR = ../..
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

# Keep standalone builds usable without any firmware image. A private
# build with the verified 5D4 dump uses only prerendered menu labels.
USB_MENU_ROM ?=
.PHONY: check_menu_face
$(BUILD_DIR)/rawusb.o: $(BUILD_DIR)/usb_masks.h
$(BUILD_DIR)/usb_masks.h: panel_font.py check_menu_face | $(BUILD_DIR)
	@if test -f "$(USB_MENU_ROM)"; then python3 $< "$(USB_MENU_ROM)" > $@.tmp; else echo '/* No local ROM. Use RBF fallback. */' > $@.tmp; fi
	@cmp -s $@.tmp $@ || mv $@.tmp $@

include ../ptp_stack.mk
