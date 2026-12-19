# Compressed 4K RAW on the 5D4: options and LJ92 encoder clock

Host analysis as of December 19, 2026. Nothing here has run on a camera.
Plan numbers come from `tools/5d4_lj4k_plan.py`; rerun it with a real
`RAW4K.LOG` (`--log`) and a measured card rate (`--card-mbps`).

## Where the port stands

- 1080p LJ92 is live: 2248 × 1265 packed RAW14 in one job, Canon's
  lossless JPEG Set/Start/Stop calls, 10/12-bit carried in a precision-14
  scan. A job takes about 21.7 ms, which is about **131 Mpx/s per core**.
- The job must avoid Canon's per-frame write that kills it mid-job, so
  the usable window at 25p is about 38 ms (`fhd_lj.h`).
- 4K uses two JPEG cores on bands in the `jp_*` path, but only as a
  rolling diagnostic. It does not keep frame cadence yet.
- A fitted Huffman table (`lj_fit14`) exists but is advisory only; Canon's
  tables are always used.

## Is the encoder fast enough for 4K?

4104 × 2166 is 8.89 Mpx per frame.

| Cores | Mpx/s per core | Band time | Fits 38 ms? |
| --- | --- | --- | --- |
| 1 | 131 (measured) | 68 ms | no |
| 2 | 131 (measured) | 34 ms | yes, 4 ms spare |
| 3 | 131 (measured) | 23 ms | yes |
| 1 | ~190 (M10-style boost) | 47 ms | no |
| 2 | ~190 (M10-style boost) | 23 ms | yes, 15 ms spare |

So **two cores already fit 4K25 on paper without any clock change**. The
margin is thin; the boost mainly buys headroom, wider frames (5208 columns)
or 30p. Measure real per-band times with the jp path before relying on it.

## The card is the real limit

At about 1.0 byte per pixel (the M10's 14-bit result), 4104 × 2166 at 25p
is **222 MB/s**. Rows the card can carry at 25p, full width:

| Bytes/pixel | Card 85 MB/s | Card 120 MB/s | Card 150 MB/s |
| --- | --- | --- | --- |
| 1.0 | 828 | 1168 | 1460 |
| 0.75 | 1104 | 1558 | 1948 |

The 5D4's CF slot is UDMA7 (167 MB/s interface) and SD is UHS-I
(104 MB/s interface); sustained writes are lower. Measure them with the
existing storage benches. Ways to close the gap, roughly in order of value:

1. **Smaller output per pixel.** Use the fitted Huffman table (the M10
   reports 25–33% smaller files) and lower precision (12/10-bit in the
   precision-14 scan cuts entropy, not encoder time). Target 0.7 B/px or
   less.
2. **Write to both cards at once.** Magic Lantern already did "card
   spanning" on the 5D3 (CF + SD, `mlv.card_spanning` in mlv_rec). Alternate MLV chunks between A: and B:
   with one writer task per card. It is worth testing whether Canon shares
   one DMA path between the two controllers.
3. **Crop height.** 4104 × 1716 (2.39:1) is 21% less data than full height.
4. **Lossy 10-bit in JPEG** (`doc/research/compression.md`): already used
   for USB wide frames. It is much smaller, at a known precision cost.
5. **USB 3 to a computer** (`usbraw4`): avoids the card entirely.

The RAM buffer only hides short deficits: with 1 GB and a 100 MB/s
deficit, recording stops after about 10 s.

## LJ92 encoder clock ("overclocking")

Only the EOS M10 fork (voncapel/eos-m10-raw) changes the encoder clock.
It writes no clock registers itself. It takes two of Canon's own
reference-counted holds once per compressed take and releases them on
every exit path:

- an `LclkChg` hold that drops the bus clock change level from 1 to 0,
- a `ClockSave` hold that stops idle clock-down.

Their notes put the clock generator at 0xD2090000 (gear registers around
0xD209F150..F158) and report the encoder going from about 100 MB/s to
237–339 MB/s, bit-identical output, no dropped frames. They report no
temperature or battery data. Their M10 function addresses are firmware
specific and must not be reused here.

The EOS R, R6 and R8 forks have no encoder clock work. EOS R and R6 use
Canon's CRX wavelet encoder, which DIGIC 6+ does not have.

What the 5D4 needs before any test:

1. In ROM1, find the `LclkChg`, `ClkgenGearApi`, `MLHClock_DUKE` and
   `ClockSave` code and their zero-argument hold/release functions; check
   whether the clock generator block is also at 0xD2090000.
2. Find which core programs the JPEG encoder (the 1080p notes say Omar
   reads the Huffman banks), and whether Canon's Set already takes a clock
   lock.
3. Read the clock level and gear values from their RAM copies (never the
   hardware registers) in idle Live View, during a 1080p LJ92 take and
   during Canon 4K MJPEG. If the level is already 0 during LJ92, 131 Mpx/s
   is already the boosted rate and there is nothing to gain.

Only then A/B the holds on the 1080p path with Verify LJ92 on, comparing
job time with 21.7 ms. Heat and battery effects are unknown; watch the
camera's temperature warning and keep takes short.

## Suggested order of work

1. ROM survey for the clock APIs and the Huffman table pointer (PC only).
2. Measure the real 4K band time with two cores, stock clock.
3. Measure sustained card rates for CF, SD and both at once.
4. Fitted Huffman through the job parameters, checked by the existing
   DHT and Verify LJ92 checks.
5. Only if 2 shows less than ~5 ms spare: the clock holds.
