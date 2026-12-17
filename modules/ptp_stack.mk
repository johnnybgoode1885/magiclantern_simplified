# Check the optimized ARM objects, including incremental module builds.
CFLAGS += -fstack-usage -fcallgraph-info=su
$(MODULE_OBJS): ../ptp_stack.mk Makefile
.PHONY: check_ptp_stack
check_ptp_stack: $(MODULE_OBJS)
	$(PYTHON3) -B ../check_ptp_stack.py $(MODULE_OBJS:.o=.ci)
$(BUILD_DIR)/$(MODULE_NAME).mo: | check_ptp_stack
