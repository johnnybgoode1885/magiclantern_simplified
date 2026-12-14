5D4 experimental RAW12 USB output
==================================

:Summary: Offline prototype for streaming completed stock 4K25 frames.
:License: GPL

This module uses the 5D4 1.3.3 core recorder exclusively. Never combine
with mlv_lite, older RAW taps, other redirect clients or capture probes.
No automatic movie start. Canon recording itself writes to the card.
A disconnect or pinned buffer requires a restart. The PTP operation
is registered only if unused. No module installation has been tested.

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

The monitor retires the queue after a second between requests or mode
exit. It cannot interrupt a blocked Canon send. A failed send retains
the uncertain allocation until restart. Do not unload during a take.
A protocol error can leave an incomplete take without summary.json.
Host tool tools/5d4_raw4.py accepts a new output directory and --frames.
A test requires operator approval, exclusive ownership, a compatible
core and confirmation that PTP remains available during Canon recording.
No wider geometry, compression, audio or automatic fallback is enabled.

A separate usbbnch synthetic --wide10 test measures the transport budget
of a 4960 x 2616 packed 10-bit crop. It does not change this RAW12 sender.
