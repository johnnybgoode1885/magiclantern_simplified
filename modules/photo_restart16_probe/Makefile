ML = ../../../magiclantern_simplified
rawprobe.mo: body.c
	arm-none-eabi-gcc -Os -D__ARM__ -nostdlib -I$(ML)/include -I$(ML)/src -I$(ML)/modules/camera_restart_probe -std=gnu99 -DCONFIG_MAGICLANTERN=1 -march=armv5te -mlong-calls -DMODULE -DMODULE_NAME=rawprobe -Werror=implicit-function-declaration -c -o $@ $<
	arm-none-eabi-strip --strip-debug --strip-unneeded --discard-all --discard-locals $@
