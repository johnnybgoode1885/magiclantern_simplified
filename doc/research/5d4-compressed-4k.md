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

### 5D4 1.3.3 ROM survey (December 19)

A read-only survey of ROM1 and an FHD Live View RAM4 dump found:

- **No Canon clock-boost API like the M10's.** None of the M10 function
  names exist. The only zero-argument reference-counted pair (main
  FE2E3249/FE2E3279, Omar FE9659C5/FE9659F5) sets D2090074 bit 0 for IPC
  clock initialization; it is not an encoder speed control. A third
  counted function (FE26A7B1) sequences a PLL enable at D209F210.
- **Clock generator setters exist** for D209F000 (low 4 bits), D209F004
  to D209F010 (2-bit fields) and D209F100/104/108 (7-bit fields, also
  used by the SD clock setters). No code was found at the M10's
  D209F150..F158. What the 2-bit fields select is unknown.
- **The encoder runs on Omar.** Set, Start and Stop are commands 306, 307
  and 308 to Omar (handlers FE9744C0, FE974948, FE97495C). Canon's
  lossless RAW job always uses **JPEG core 2** (D0120000). Canon's 4K
  MJPEG uses cores 0 and 1 (D0100000, D0110000), giving **whole frames
  to alternate cores** by frame parity, not bands.
- Start takes no frequency hold. Set takes Canon's resource manager
  semaphore and enables fixed resources, including the core 2 gate.
- `rsc[5]` (FEDF6948) is a shared-SRAM routing table, not Huffman data.
  The Huffman source for mode 0 is a 96-byte RAM table at 01D5FDD4
  (a copy of ROM FEB1A448). Set passes it through param[13] and loads it
  into the core 2 banks at D0120400 and D0120440 (12 words each).
- The per-frame D0082408 bit 28 write comes from Omar's DetSeqT
  detection task (resource 11A). That is a strong candidate for what
  kills long jobs in 4K standby, but not yet confirmed in 4K.
- One RAW output descriptor accepts up to 536,788,994 bytes, so an
  8 MB band is fine.
- **CF and SD use separate DMA engines** (C8130000 and C8020000) and the
  filesystem takes a per-drive semaphore, so writing both cards at once
  should overlap. Shared memory bandwidth is still unmeasured.

What this changes:

1. **Clock boost: parked.** Raising the encoder clock would mean writing
   undocumented clock-generator fields directly. An earlier direct write
   to encoder table registers on this port lost camera response, so this
   is not worth the risk until a Canon caller is found that switches
   those fields for a heavier movie mode.
2. **Whole-frame interleaving looks better than bands**, if a job on the
   core in use survives the DetSeqT write. Each core then has two or
   three frame periods per job (`--whole-frames` in the planner).
   Canon's lossless job is fixed to core 2, so using cores 0 and 1 for
   RAW needs ML to drive them itself; check how the dual-JPEG path does
   this today before extending it.
3. **Fitted Huffman:** swap the 96-byte RAM table at 01D5FDD4 for the
   fitted one just before Set and restore it right after Set returns,
   with Verify LJ92 on. Do not write the bank registers directly.
4. **Card spanning is the most promising bandwidth gain.** The existing
   bench module already has a "CF+SD write benchmark" that writes both
   cards at once; run it to measure the combined rate.

## Suggested order of work

1. Measure sustained card rates for CF, SD and both at once (rawbench
   Write sweep per card, bench CF+SD write benchmark).
2. Measure the real 4K job time, in bands and as whole frames, and
   whether a whole-frame job survives the DetSeqT write.
3. Fitted Huffman by swapping the RAM table around Set, checked by the
   existing DHT and Verify LJ92 checks.
4. Card spanning in the 5D4 recorder if step 1 shows the cards add up.
5. Clock boost only if a Canon caller of the D209F004..010 fields turns
   up in a heavier mode.
