5D4 RAW USB status
==================

Enable the rawusb module once on firmware 1.3.3. On each boot it starts USB
status and log downloads, installs the experimental local-controls hooks
when Canon's handlers are ready, and accepts repeated USB module or build
updates. Restart to load the files on the card.
Leave movie Live View visible for a few seconds before plugging in USB.
The module keeps RAW geometry and buffer diagnostics in RAM until restart.
Run tools/5d4_raw_usb.py with Python and PyUSB to read them.

After installing this version of rawusb and restarting once, build the
diagnostic object with `make -C modules/rawprobe`. Activate and run it in
one session with `tools/5d4_raw_usb.py --reload-probe
modules/rawprobe/build/rawprobe.mo --raw-progress`. The replacement lasts
until restart. Probe code runs synchronously and must own no background
tasks, timers, or registered callbacks.

Booting with USB connected
--------------------------

If the cable was in, or Canon hit an internal error during boot,
ML/LOGS/USBBOOT.LOG records the cable state and the text of the error.
The ML core postpones Canon's USB connection until this module is ready.
ML/LOGS/USBHOLD.LOG records when it was released.
