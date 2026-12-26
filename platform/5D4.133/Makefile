MODEL = 5D4
FW_VERSION = 133

TOP_DIR = ../..

AUTOEXEC_BASE = 0x800000
FIR_BASE = 0x800120

#CANON_FIR  = 5D400133.FIR
#UPDATE_NAME_FIR = DUMP_5D4.FIR
MAIN_FIRMWARE_ADDR = 0xFE0A0000

# RESTARTSTART is the location in mem that ML binary will be copied to.
# This should be user_mem_start from cstart struct, aligned up to 0x10.
RESTARTSTART    = 0x1cc400

# Cortex R4
CFLAGS_PLATFORM += -mthumb -mlong-calls
PLATFORM_ARCH = armv7-r

ML_BOOT_OBJ     = boot-d678.o
ML_SRC_EXTRA_OBJS += $(BUILD_DIR)/function_overrides.o
ML_SRC_EXTRA_OBJS += $(BUILD_DIR)/usb_hold.o
ML_SRC_EXTRA_OBJS += $(BUILD_DIR)/canon_ui.o
ML_SRC_EXTRA_OBJS += $(BUILD_DIR)/afma.o

include ../Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/cam_complete

# The generic EDMAC module links legacy DMA tests. Package only the
# shadow viewer on this port, without changing other cameras' modules.
.PHONY: $(ZIP_DIR)
# Standalone builds must also check for changes in shared module sources.
# Multi-camera builds coordinate that step in the parent Makefile.
ifeq ($(MAKELEVEL),0)
.PHONY: $(MODULES_DIR)/$(BUILD_DIR)/default_modules_complete
endif
# When the original capture workspace is present, verify the actual dumps.
# Standalone source distributions still check the pinned stub inventory.
RESEARCH_5D4 ?=
VIEWER_DIR = $(MODULES_DIR)/dev_tools/edmac_5d4
RAWBENCH_DIR = $(MODULES_DIR)/rawbench
MLV_LITE_DIR = $(MODULES_DIR)/raw_video/mlv_lite
ENABLED_MODULES = adv_int arkanoid bench edmac file_man filmlook lua mfconf mlv_lite
zip_contents:: | $(BUILD_DIR)
	# Remove stale copies from incremental builds. Neither has a 5D4 backend.
	rm -f $(ZIP_MODULES_DIR)/crop_rec.mo $(ZIP_MODULES_DIR)/dual_iso.mo
	$(MAKE) -C $(VIEWER_DIR)
	$(MAKE) -C $(RAWBENCH_DIR)
	$(MAKE) -C $(MLV_LITE_DIR) MLV_5D4=1 BUILD_DIR=build_5d4
	$(CP) $(MLV_LITE_DIR)/build_5d4/mlv_lite.mo $(CAM_MODULES_DIR)/
	$(CP) $(MLV_LITE_DIR)/build_5d4/mlv_lite.mo $(ZIP_MODULES_DIR)/
	$(CP) $(RAWBENCH_DIR)/build/rawbench.mo $(CAM_MODULES_DIR)/
	$(CP) $(RAWBENCH_DIR)/build/rawbench.mo $(ZIP_MODULES_DIR)/
ifeq ($(ML_ANALYZE),1)
	$(PYTHON3) check_analysis.py $(filter %.o,$(ML_OBJS) $(ML_REBOOT_OBJ))
endif
	$(CP) $(VIEWER_DIR)/build/edmac.mo $(CAM_MODULES_DIR)/
	$(CP) $(VIEWER_DIR)/build/edmac.mo $(ZIP_MODULES_DIR)/
	mkdir -p $(ZIP_DIR)/ML/SETTINGS
	@for mod in $(ENABLED_MODULES); do \
	    rm -f $(ZIP_MODULES_DIR)/$$mod.hid && \
	    touch $(ZIP_DIR)/ML/SETTINGS/$$mod.en || exit 1; \
	done
	$(PYTHON3) -B check_recording.py
	$(PYTHON3) -B check_rawbench.py $(BUILD_DIR)/rawbench.json
	$(PYTHON3) check_foundation.py $(RESEARCH_5D4)

# Include the separate Filmlook data and license notices in the card image.
zip_contents::
	mkdir -p $(ZIP_DIR)/ML/data $(ZIP_DIR)/ML/NOTICE
	$(PYTHON3) -B -c "import sys; sys.path.insert(0,'../../modules/filmlook'); import pack; open('$(ZIP_DIR)/ML/data/FILM.LUT','wb').write(pack.card_data())"
	$(CP) ../../modules/filmlook/licenses/*.txt ../../modules/filmlook/SOURCES.md $(ZIP_DIR)/ML/NOTICE/
