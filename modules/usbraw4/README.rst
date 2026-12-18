5D4 experimental RAW12 USB output
==================================

:Summary: Experimental sender for completed 5D4 4K25 RAW12 frames.
:License: GPL

This module uses the 5D4 1.3.3 core recorder exclusively. Never combine
with mlv_lite, older RAW taps, other redirect clients or capture probes.
No automatic movie start. Canon recording itself writes to the card.
A disconnect or pinned buffer requires a restart. The PTP operation
is registered only if unused. The shared sender has been tested on hardware
using the section1 USB probe with card RAW disabled. This does not cover
standalone module installation or coexistence with another RAW recorder.

Offline verification
--------------------

Run make here, then python3 -B tests/verify.py FIXTURE_DIR.
The decoder test uses the existing tools/5d4_stream_lj92.c in this tree.
The disk test takes the same data path and a second argument naming a
temporary workspace on the target drive. Allow 3.5 GB free. It deletes
only its synthetic output.

Protocol draft
--------------

Vendor operation A1ED, one parameter. 52340010 returns the signature,
frame bytes, mode eligibility, busy and restart required. The next four
selectors are start, next frame, stop and read last stats. Start requires
an existing 4K25 recording and checks both DMA geometries via the core.
The pool requires two or three slots per MEM1 half. A frame uses four
synchronous sends with the total length on the first call. Responses
include sequence, writer microseconds, slot, wait and transmit time.
The core statistics are writer requests, completed, no free buffer,
reader fallback and lost completion. Startup and shutdown may add extra
requests. The host writes packed frames in delivery order plus a JSONL
index and flags any suspect cadence, duplicate hash or pool loss.

Recovery
--------

The monitor retires the queue after a second without host progress.
If Canon stops, NEXT closes capture and drains the completed tail in
writer order, including frames completed during shutdown. It cannot interrupt a blocked Canon send. A failed send retains
the uncertain allocation until restart. Do not unload during a take.
A protocol error can leave an incomplete take without summary.json.
Host tool tools/5d4_raw4.py accepts a new output directory and --frames.

Host conversion
---------------

Use ML5D4_USB_NATIVE=1 with the built native transport. The receiver
does not start or stop Canon's simultaneous MJPEG recording.

Run tools/5d4_raw4_mlv.py TAKE OUTPUT.MLV --dci on a finished directory.
This checks journal order, cadence and hashes, crops 4104 x 2166 to
4096 x 2160 at (4, 2) to preserve Bayer phase and splits at 0xf0000000
bytes. Keep .M00 and subsequent pieces beside the .MLV. The default
without --dci preserves the entire raster. Use --recover-prefix only
for interrupted takes without a summary. A recovered prefix is not proof
that the whole recording was delivered.


Test scope
----------

A test requires operator approval, exclusive ownership, a compatible
core and confirmation that PTP remains available during Canon recording.
No wider geometry, compression, audio or automatic fallback is enabled.

A separate usbbnch synthetic --wide10 test measures the transport budget
of a 4960 x 2616 packed 10-bit crop. It does not change this RAW12 sender.
See doc/5d4-research/external-recording.md for the scope and limits.
