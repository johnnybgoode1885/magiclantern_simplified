usbstor
-------

Export of both cards over the PTP connection the 5D Mark IV already uses.
Version 2 is writable: the host tool ``tools/5d4_storage.py`` mounts A:
and B: read/write. The firmware image has no USB mass-storage or MTP class,
and Canon rejects PTP SendObject.

Restart with the USB cable unplugged to load the module. Leave the
cable out until the camera is up, then connect and run the host tool.

:License: GPL
