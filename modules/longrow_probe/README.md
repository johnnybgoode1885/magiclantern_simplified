# EOS 5D Mark IV 5208-column readout probe

This opt-in Magic Lantern diagnostic is for firmware **1.3.3** in idle 4K25
movie Live View. It widens the stock 4104-column image to 5208 columns while
preserving the AF block. The complete 6784-column wire row goes into an
owned RAW buffer. The probe redirects each DMA request before selecting the
longer layout, updates both line-time columns (including the one used by
Canon's audio-sync correction), and checks that stock RAW comes back.

## Camera evidence

The original RAM-only probe on a physical 5D Mark IV produced a
**5208 × 2214 RAW14** image at **25.00 fps sensor cadence**, corresponding to
a horizontal crop of **1.29×** (stock 4K is 1.64×). The RAW tap wrote every
second frame, about 12.5 buffer writes per second. Row checks and sampled
image data showed straight rows across the wider image. The run returned
to stock Live View.

Canon's Live View displayed line corruption while the row was widened. The
test did not record a clip to card or verify continuous 25 fps RAW delivery,
sound, autofocus quality or thermal behavior. This port has been built and
tested in synthetic simulation. Camera verification applies to the original
probe implementation.

## Build and run

```sh
make -C modules/longrow_probe
make -C modules/longrow_probe test
```

The host test uses synthetic inputs on x86-64 Linux. It covers normal runs,
clock wrap, mismatched firmware state, stalls, recovery, and keeping the
module resident if recovery fails. The firmware object is
`modules/longrow_probe/build/rawprobe.mo`.

Use a `rawusb.mo` from this revision or later. Build it from
`modules/rawusb` (PTP-only) or `modules/usbplus` (combined) to match the
installed bridge. The probe uses ABI 2, so older bridges reject the load.

For a deliberate camera test, start with a charged body and exclusive USB
access. Use Canon stock 4K25 movie Live View, standard magnification, the
menus closed, recording stopped, and Magic Lantern RAW video enabled but
idle. Keep the USB cable connected. The probe restarts Live View and changes
volatile sensor timing during the test. It runs once per load.

```sh
python3 tools/5d4_raw_usb.py \
    --reload-probe modules/longrow_probe/build/rawprobe.mo --probe-words 7
```

The JSON result contains seven tagged rows under `probe_words`. Each row
has a tag followed by three 32-bit words.

| Tag | Result |
| --- | --- |
| `0x59000000` | Status (0 means success), completed phases in the low 16 bits of word 2, final sample read time in microseconds |
| `0x59000001` | Sensor list pointer, restore flags, Live View progress counters. In the restore flags, bit 8 marks a pinned probe, bit 9 marks the RAW tap active, and bits 10 and 11 confirm the stock AF span and driver table. |
| `0x59000002` | Owned buffer, driver hook counters, redirected requests |
| `0x59000003` | Image columns, rows, total wire columns |
| `0x59000004` | Original periods and clocks, original readout limits, number of timing rows patched |
| `0x59000005` | Width-list updates, timing-table updates, sample retries |
| `0x59000006` | Measured long-row periods, clocks per row pair, and the audio-sync period count |

The five phases are stock RAW, stock RAW into the owned buffer, the complete
stock wire row, the long wire row, and stock RAW again. A completed run
reports status 0, five phases, and the stock flags set with the RAW tap
released. If the pinned flag is set, Live View stalls, or the probe request
times out, stop and power-cycle the camera by hand. The bridge refuses to
replace a pinned probe so the DMA buffer and callbacks remain valid until
power-off.
