# Alternative rawusb.mo. Keep the regular build and its output intact.
MODULE_NAME = rawusb
MODULE_OBJS = $(BUILD_DIR)/rawusb.o $(BUILD_DIR)/usbstor.o
MODULE_CFLAGS += -DUSB_COMBINED
vpath %.c ../rawusb:../usbstor
TOP_DIR = ../..
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

# Optional local labels. Release builds always use ML's bitmap fonts.
USB_MENU_FONT ?=
ifeq ($(ML_RELEASE_5D4),1)
override USB_MENU_FONT :=
endif
.PHONY: check_menu_face
$(BUILD_DIR)/rawusb.o: $(BUILD_DIR)/usb_masks.h
$(BUILD_DIR)/usb_masks.h: panel_font.py check_menu_face | $(BUILD_DIR)
	@if test -f "$(USB_MENU_FONT)"; then python3 $< "$(USB_MENU_FONT)" > $@.tmp; else echo '/* No custom font. Use RBF fallback. */' > $@.tmp; fi
	@cmp -s $@.tmp $@ || mv $@.tmp $@

include ../ptp_stack.mk
