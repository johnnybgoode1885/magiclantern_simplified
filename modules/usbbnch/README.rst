USB send benchmark
==================

Optional 5D4 1.3.3 diagnostic. Enable usbbnch alongside rawusb and restart.
Use only while idle. Sends a bounded synthetic payload on PTP operation
0xA1EB. No access to captured pixels or cards. Disable and restart to unload.

:Summary: Test synthetic USB transfers while idle.
:License: GPL

Allocation reuse and task accounting
------------------------------------

The optional 0x424f page family reserves one DMA-capable synthetic source
with 16 KiB of padding for shifted windows, fills it once, then sends
immutable data. The test releases it with command zero. A transport failure
may prevent cleanup. Restart before normal shooting if a test is interrupted.
The allocation also expires at the request limit or module shutdown.

Host measurements
-----------------

Use the Linux receiver in tools/5d4_usb_async.c with --profile 1 or
--steady 4. The argument is the source capacity in MiB before padding.
These options reset Magic Lantern's shared task monitor interval. The
first sample includes earlier activity and is discarded. The PTP task
counter is a scheduler measurement for the calling task only. No idle
task time was identified on the tested build. Avoid interpreting it as
whole-camera CPU usage. Use exclusive USB while idle.
The steady test accepts either Live View state and checks it stays fixed.
The mixed profile requires Live View and previously encountered timeouts.

Overlapped verification
-----------------------

Use --pipeline for 256 synthetic 16 MiB commands or --wide10 for
256 commands of 16,219,200 bytes (4960 x 2616 at ten bits per pixel).
Both check every word and require exclusive USB access. The latter
requires this build's length query. Neither mode captures sensor data.
The elapsed interval includes final verification. Restart after a
timeout or disconnection.
