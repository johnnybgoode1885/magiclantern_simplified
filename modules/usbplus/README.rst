5D4 USB services
================

Experimental combined rawusb.mo for 5D4 1.3.3. Disable standalone
usbstor, usbbnch and usbmode. Requires PTP and a trusted host.

:License: GPL

:Summary: PTP, Files, RAW video, Webcam and two native storage modes.

USB mode
--------

Connect at startup or while idle. The full-screen list highlights the
last choice until SET confirms. PTP stays active while browsing. Use the dial or joystick to navigate.
Host controls accept PTP and dismiss the list. Inspect leaves it open.

Unmount or stop capture first. Files starts read-only. Enable USB
card writes only before mounting if needed. RAW uses stock 1080p25
movie LV. Webcam sends preview. Both require Linux companion tools.

Remember the choice
-------------------

Press INFO to mark "Don't ask again", then SET. Later connections start
that mode without the list. Turn on Prefs > Ask USB mode to see the list
again. Switch once under Prefs > USB mode. Normal config saving keeps the
choice, so switch the camera off normally afterwards.

A remembered File storage or Camera FS shares the card three seconds after
every connection. It is skipped, and USB stays in PTP, if a recording is
running, or for File storage if Live View is on. After an eject the camera
stays in PTP until the cable is unplugged.

Display
-------

With the matching 5D4 1.3.3 reference dump and Pillow on the build host,
the menu uses anti-aliased CUD Gothic labels. Set USB_MENU_ROM to the
path of LOGS/ROM1.BIN if outside the workspace. Without the ROM, the
selector uses ML bitmap fonts. No font engine runs on the camera.

Native SD storage trial
-----------------------

5D4 1.3.3 SuperSpeed only. Use a backed-up single-partition SD card.
Stop recording, leave Live View and close all host camera clients. Choose
File storage with SET. Canon releases B and Linux sees the actual disk.
Host writes can change or delete pictures and boot files. Eject the drive
in the file manager before disconnecting. V12 reopens the selector after eject. No helper is needed. PTP files
is a separate service. If remount fails, restart after ejecting.

Camera FS
---------

With Live View off, V15 presents a compatible SD card under CAMERA_FS/mnt/sd
with full read and write access. Keep card changes inside this directory.
Only use a backed-up card. Eject CAMERA_FS before unplugging.
Stock movie 1080p25 Live View retains the V14 read-only card view and
sensor disk. See doc/5d4-research/usb-storage.md for the test limits.

Recorder restart on 5D4
-----------------------

With a matching mlv_lite and rawusb, use
``python3 tools/5d4_control.py restart-recorder`` from the ML checkout
in idle movie Live View. Leave USB writes off. The command returns
the previous and new RAW task IDs, generation and before/after checked
camera state. An unanswered chooser accepts PTP, while an explicitly
selected other mode blocks the command.

Only the idle RAW supervisor task is replaced. The command cannot load
updated code, recover a dead encoder, repair exposure or restart Canon.
It does not pause Live View. Automatic RAW geometry retry is inhibited
until Live View exits externally. An error can mean a missing ACK after
handoff. Inspect state before considering another request. Never use
a camera reboot as an automatic fallback.
