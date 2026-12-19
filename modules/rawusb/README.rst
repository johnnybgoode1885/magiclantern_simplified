5D4 RAW USB status
==================

Enable the rawusb module once on firmware 1.3.3. On each boot it starts USB
status and log downloads, installs the experimental local-controls hooks
when Canon's handlers are ready, and accepts repeated USB module or build
updates. Restart to load the files on the card.
Leave movie Live View visible for a few seconds before plugging in USB.
The module keeps RAW geometry and buffer diagnostics in RAM until restart.
Run tools/5d4_raw_usb.py with Python and PyUSB to read them.

Reloadable diagnostics
----------------------

After installing this version of rawusb and restarting once, build the
diagnostic object with `make -C modules/rawprobe`. Activate and run it in
one session with `tools/5d4_raw_usb.py --reload-probe
modules/rawprobe/build/rawprobe.mo --raw-progress`. The replacement lasts
until restart. Probe code runs synchronously and must own no background
tasks, timers, or registered callbacks after a normal run. ABI 2 probes
provide a nonblocking `rawprobe_can_unload` check. If a failed diagnostic
still owns a camera buffer or hook, the bridge holds it resident until
the camera is power-cycled.

Booting with USB connected
--------------------------

If the cable was in, or Canon hit an internal error during boot,
ML/LOGS/USBBOOT.LOG records the cable state and the text of the error.
The ML core postpones Canon's USB connection until this module is ready.
ML/LOGS/USBHOLD.LOG records when it was released.

5D4 RAM transfer benchmark
--------------------------

The optional capability 0x400 enables synthetic PTP reads. Use an idle
camera, keep recording off throughout, and reserve the PTP interface.
Run python3 tools/5d4_usb_ram_bench.py --rounds 1 --max-kib 64 first.
Then omit --max-kib to exercise 64 KiB, 1 MiB, 4 MiB and 16 MiB.
Each output line is JSON. Run python3 modules/rawusb/tests/test_ram.py
for the offline C sender and Python receiver test.

Timing and limits
-----------------

The device uses a private allocation of at most 73,696 bytes. Each 64 KiB
send advances the immutable source window by 32 bytes. The host checks
every byte against the request seed and part index after stopping its timer.
Timing covers individual command/data/response transactions. The camera
timer covers the synchronous send loop only. Gaps between host reads include
the transfer time of each read. No benchmark payload uses the camera cards.
This tests repeated access to a small region, not continuous capture from
a frame ring or sustainable disk recording.
