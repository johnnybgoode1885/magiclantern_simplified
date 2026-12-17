MODULE_NAME = mfconf
MODULE_OBJS = $(BUILD_DIR)/mfconf.o
TOP_DIR = ../..
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete

# Convert the bundled RLE8 files on the host. No bitmap decoding on camera.
CROP_INPUTS = $(TOP_DIR)/data/cropmks_rle/hd_ta.bmp \
              $(addprefix $(TOP_DIR)/data/cropmks/,CineSco2.bmp PhiVideo.bmp PhiPhoto.bmp CrssMtr2.bmp Passport.bmp)
$(BUILD_DIR)/crop_points.h: crop_points.py $(CROP_INPUTS) | $(BUILD_DIR)
	python3 $< > $@.tmp
	mv $@.tmp $@

$(BUILD_DIR)/mfconf.o: $(BUILD_DIR)/crop_points.h
