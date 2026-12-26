#!/bin/bash
set -eu
ulimit -c 0
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
make >"$work/build.log" || { cat "$work/build.log"; exit 1; }
arm-none-eabi-objcopy --globalize-symbol=popup --globalize-symbol=usb_painted --globalize-symbol=usb_raw_key --globalize-symbol=usb_key --globalize-symbol=rawusb_status --globalize-symbol=files_ready --globalize-symbol=usb_writes build/rawusb.o "$work/bridge.o"
arm-none-eabi-objcopy --globalize-symbol=usbstor_handle build/usbstor.o "$work/files.o"
arm-none-eabi-gcc -Os -Wall -Werror -Wno-unused-function -Wno-format -Wno-attribute-alias -fno-strict-aliasing -ffreestanding -ffunction-sections \
  -march=armv5te -mlong-calls -D__ARM__ -DMODULE -DMODULE_NAME=mlv_lite -DCONFIG_MAGICLANTERN \
  -I../../src -I../../include -I. -c tests/mirror_writer.c -o "$work/recorder.o"
arm-none-eabi-gcc -O2 -Wall -Werror -marm -mcpu=cortex-r5 -ffreestanding -nostartfiles \
  -Wl,-e,_start,-Ttext=0x100000,--section-start=.mock_media=0x45000000,--section-start=.mock_heap=0x41000000,--section-start=.fio_mock=0x941c,--section-start=.vbus_mock=0x9878,--section-start=.rename_mock=0xfe494338 \
  -Wl,--unresolved-symbols=ignore-all tests/arm_bridge.c "$work/recorder.o" "$work/bridge.o" "$work/files.o" -o "$work/bridge"
timeout 120s qemu-arm -cpu cortex-r5 "$work/bridge"
