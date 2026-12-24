# Native preview

The camera applies a color matrix in its display pipeline. The worker
checks for changes every 10 ms while enabled. It submits a new matrix
only when the look or adjustments change. Initial activation and restore
require five consecutive buffer changes with stock controls. A tap to
compare requests stock color immediately on the next worker poll.

The worker allows three buffer changes for a new look and fifteen for
the first stock frame during recovery. A confirmation run already in
progress can use up to four more frames to reach five consecutive matches. A gap of 1.5 seconds without a buffer change counts as a stall.
When interrupted during a switch, the worker recognizes both the previous
and requested matrices. It checks the two matrix banks before resetting
them. An unfamiliar configuration receives no write.

If the requested look has yet to appear, five stock frames alone cannot
confirm recovery. The worker watches for the full fifteen changes and
resets a late look if it appears. This is a bounded observation window.
Firmware delays beyond that window have not been ruled out. Module
unload waits up to five seconds while the panel remains accessible.

SET shortcuts resume after a verified look or a confirmed comparison.
While a new look is pending, only a SET gesture already in progress can
keep browsing. Multiple turns update the selection immediately. The worker
submits the latest selection once the preceding look is verified.

After a look is active, a null buffer immediately suspends shortcuts and
new look submissions. An unchanged buffer suspends them after 1.5 seconds.
The worker waits for a different nonzero buffer and checks the matrix
before continuing. Restoration on exit remains a separate operation.

A pending LUT load runs after recovery, even if the menu has closed.
A failed restore disables preview until restart. That now means one of our
matrices is still active after its reset. Nothing else asks for a restart.

Canon's display setup for FHD and 4K bypasses this panel bank but leaves its
matrix words as they were. The stock check therefore ignores parameters of a
bypassed bank. If Canon replaces the panel, the preview stays on and the look
returns after five stock frames. Four losses without a 50-frame hold turn it
off. A feed frozen for 1.5 seconds pauses recovery until a new frame arrives.

Photo half-press requests restoration. A quick shutter press may beat
the worker. Turn preview off before capture or recording. The worker
defers recovery during recording, paused LV and loss of the display path.

Validation
----------

Run `cc -O2 tests/preview.c -o /tmp/filmlook-preview && /tmp/filmlook-preview`
from the filmlook module directory for a synthetic worker test. It checks mode gating,
one submission across 1,000 unchanged frames, two-frame delays at 40,
100 and 300 ms per frame, late and cancelled updates, shortcut pairing,
rapid dial input, null and frozen buffers, LUT requests and restoration. It cannot measure LCD cadence.

For a physical check,
compare the same moving subject with preview off and on at a fixed
exposure. Film the LCD externally at high frame rate and count repeated
frames and gaps over equal intervals. Check framing and restored color.


## Halation replay

Run from the module directory.

```sh
cc -O2 -Wall -Wextra -Werror tests/halation.c -o /tmp/filmlook-halo
/tmp/filmlook-halo
arm-none-eabi-gcc -O2 -mcpu=cortex-a9 -marm -ffreestanding -nostdlib -DARM_REPLAY -Wl,-e,_start tests/halation.c -o /tmp/filmlook-halo-arm -lgcc
qemu-arm /tmp/filmlook-halo-arm
```

Synthetic UYVY and RGBA surfaces exercise the actual filter and cleanup
with mocked mode, descriptor and lock state. The optional workspace uses
about 443 KiB. Two box filters spread luma above 195 toward darker cells.
The 900 by 504 crop assumes a centered LCD image. Verify registration,
translucency, refresh cadence and cleanup on hardware before relying on it.

## Photo and movie looks

```sh
clang -g -O1 -fsanitize=address,undefined tests/files.c -lm -o /tmp/filmlook-files
/tmp/filmlook-files [RAM4.BIN]
```

The test runs lucky.h and files.h on a synthetic or saved RAM image. It checks
every written address, exact restoration, refusal of unknown tables, recording
and photo locks, a Canon reload, and the color against a floating point model.
