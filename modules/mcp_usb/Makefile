MODULE_NAME = mcpusb
MODULE_OBJS = \
	$(BUILD_DIR)/mcp_usb.o \
	$(BUILD_DIR)/wire.o \
	$(BUILD_DIR)/json.o \
	$(BUILD_DIR)/jsonrpc.o \
	$(BUILD_DIR)/schema.o \
	$(BUILD_DIR)/schema_gen.o \
	$(BUILD_DIR)/jobs.o \
	$(BUILD_DIR)/handles.o \
	$(BUILD_DIR)/events.o \
	$(BUILD_DIR)/policy.o \
	$(BUILD_DIR)/camera_state.o \
	$(BUILD_DIR)/svc_device.o \
	$(BUILD_DIR)/svc_fs.o \
	$(BUILD_DIR)/svc_ram.o \
	$(BUILD_DIR)/svc_canon.o \
	$(BUILD_DIR)/movie_format.o \
	$(BUILD_DIR)/movie_rec.o \
	$(BUILD_DIR)/svc_capture.o \
	$(BUILD_DIR)/svc_liveview.o \
	$(BUILD_DIR)/svc_sensors.o \
	$(BUILD_DIR)/svc_ml_config.o \
	$(BUILD_DIR)/svc_update.o \
	$(BUILD_DIR)/svc_power.o \
	$(BUILD_DIR)/svc_diag.o \
	$(BUILD_DIR)/sha256.o \
	$(BUILD_DIR)/svc_ui.o \
	$(BUILD_DIR)/ui_remote.o \
	$(BUILD_DIR)/platform_ml.o \
	$(BUILD_DIR)/dispatch.o
TOP_DIR = ../..
include $(TOP_DIR)/modules/Makefile
.DEFAULT_GOAL := $(BUILD_DIR)/module_complete
include ../ptp_stack.mk
