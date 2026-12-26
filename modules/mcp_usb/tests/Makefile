CORE = ../wire.c ../json.c ../jsonrpc.c ../schema.c ../schema_gen.c ../jobs.c \
	../handles.c ../events.c ../policy.c ../camera_state.c ../svc_device.c \
	../svc_fs.c ../svc_ram.c ../svc_canon.c ../svc_capture.c ../svc_liveview.c \
	../svc_sensors.c ../svc_ml_config.c ../svc_update.c ../svc_power.c \
	../svc_diag.c ../svc_ui.c ../sha256.c ../movie_format.c ../movie_rec.c ../platform_host.c ../dispatch.c

CFLAGS = -std=gnu99 -O1 -g -Wall -Wextra -Werror -DMCP_HOST -I..
# gcc ASan needs the distro runtime sonames. Fall back to clang when they are absent.
ifeq ($(SANITIZE),1)
CC = clang
CFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer
else ifneq ($(and $(wildcard /usr/lib64/libasan.so.* /usr/lib/*-linux-gnu/libasan.so.*),$(wildcard /usr/lib64/libubsan.so.* /usr/lib/*-linux-gnu/libubsan.so.*)),)
CFLAGS += -fsanitize=address,undefined
endif

.PHONY: all test clean
all: test_core mcp_sim

test_core: test_core.c $(CORE)
	$(CC) $(CFLAGS) -o $@ test_core.c $(CORE)

mcp_sim: mcp_sim.c $(CORE)
	$(CC) $(CFLAGS) -o $@ mcp_sim.c $(CORE)

test: test_core mcp_sim
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ./test_core

clean:
	rm -f test_core mcp_sim
