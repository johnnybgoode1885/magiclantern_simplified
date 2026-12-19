# 5D4 1.3.3: wider 4K, binning, H.264 4K and the camera MCP service

Status of each item, as of branch `dev` at 0d17b76. Everything here is
host analysis. Nothing in this note has been run on a camera, and the
numbers marked *estimate* come from a two-point model, not measurement.

| Feature | State |
| --- | --- |
| Wider 4K RAW | 5208 × 2214 RAW14 seen in memory once (longrow_probe). Not recorded to card. |
| Less-cropped MJPEG | Not started. Canon's YUV/preview path showed line corruption with the wider row. |
| H.264 4K | Blocked: needs ROM analysis of the H.264 encoder limits. |
| Binned 4K | Not started. Needs the CMOS register that selects 3× horizontal sampling. |
| Camera MCP service | Implemented (mcp_usb, 120 tools), host-tested, not camera-validated. |

## Readout time sets the limit

`longrow_probe` gives two points of the line-time model at 50 MHz:
the stock 5680-column wire row takes 1444 clocks per period and the
6784-column long row takes 1724. That is about **0.254 clocks per wire
column** with a negligible constant. A wire row is
144 (margin) + image + 88 (gap) + 1344 (AF block).

At 25p a frame is 2,000,000 clocks. Taking the long mode's 53 blanking
periods as fixed (*estimate*):

| Image columns | AF block | Wire columns | Clocks/period | Max rows at 25p |
| --- | --- | --- | --- | --- |
| 4104 (stock) | kept | 5680 | 1444 | ~2664 |
| 5208 (probe) | kept | 6784 | 1724 | ~2214 |
| 6720 (full) | kept | 8296 | ~2107 | ~1790 |
| 5208 | dropped | 5440 | ~1383 | ~2786 |
| 6720 (full) | dropped | 6952 | ~1767 | ~2158 |

The stock row predicts ~2664 rows, which matches the 2670-row raster
already modeled in `modules/usbraw4/wide14.h`, so the model looks sane.

Two conclusions:

1. **Dropping the 1344-column AF block is worth more than anything else.**
   With AF off, a full-width 6720-column row fits about 2158 rows at 25p,
   which is close to a full 16:9 at 1:1 sampling. With the AF block kept,
   full width falls to about 1790 rows.
2. Every extra image column costs line time, so width and height trade
   against each other at a fixed frame rate. 24p buys about 4% more rows.

## Data rate decides what can be recorded

Uncompressed rate at 25 fps, in MB/s:

| Frame | 14-bit | 12-bit | 10-bit |
| --- | --- | --- | --- |
| 4096 × 2160 | 387 | 332 | 276 |
| 5208 × 2214 | 504 | 432 | 360 |
| 5208 × 1600 | 365 | 312 | 260 |
| 6720 × 1790 | 526 | 451 | 376 |
| 6720 × 2156 | 634 | 543 | 453 |

Canon's CF and SD interfaces cannot take any of these uncompressed.
Card recording of a wider image needs LJ92 *and* lower precision or
height. The most realistic first target is **5208 wide, 10 or 12-bit
LJ92, 2.39:1 or 2:1 height**, then widen. USB 3 output (usbraw4) is the
other route for full-width frames. Measure real LJ92 ratios on wide
footage before choosing; they depend on noise and ISO.

## Why the wider image came out skewed

A shear means the frame was read with a row stride that differs from the
stride the RAW writer used. The likeliest causes, in order:

1. **The decoder's row width does not match the wire row.** The wire row
   includes the margin, the 88-column gap and (unless dropped) the AF
   block. Expected shear per row if one of them is missed: 88 columns =
   154 bytes at 14-bit, AF block = 1344 columns = 2352 bytes at 14-bit.
   `modules/usbraw4/wide14.h` assumes a 5680-column row with no padding;
   that is only right if the widened image plus margin and gap total
   exactly 5680.
2. **The writer kept its old row size.** After `lv_set_raw_wp` the ch8
   writer keeps its previous size until Live View restarts (see
   `fhd_lj.h`, v34). `mlv_lite` now warns when the ch8 size shadow and
   `raw_info.pitch` differ.
3. **Host reassembly of stripes or halves with the wrong width.**

To measure it, cut one frame from a skewed recording or dump and run:

```sh
python3 tools/5d4_find_stride.py frame.bin --nominal 9940 --span 4096
```

`--nominal` is the stride the decoder used (9940 for 5680 columns at
14-bit). The output gives the real stride and the shear in pixels at 12
and 14 bits. Compare the shear with the 154 / 2352 byte values above.

## Less-cropped MJPEG

Canon encodes 4K MJPEG from YUV in two stripes (one stripe is 2064 × 2160).
The longrow run showed line corruption on the Live View display, which
means the YUV/preview stages still assume the stock 4104-column image.
Wider MJPEG needs those stage widths, the stripe split (probably three
stripes) and the JPEG job sizes changed together. That is a larger and
riskier change than the RAW tap. Suggested order:

1. Read the stage widths of the 4K YUV path (the same descriptors that
   `imac_state_probe` and `jp_*` read) in stock and in the long row, to
   find which ones stayed at 4104.
2. Encode a wider YUV frame from RAM with the JPEG engine in a probe, no
   Canon recording, and check the result offline.
3. Only then attach it to Canon's movie writer.

An untested idea: the JPEG engine already compresses Bayer data losslessly
for the dual-JPEG RAW14 path. A lossy mode on the four Bayer planes would
cut the data rate far more than LJ92. Nobody has tried it on this camera.

## H.264 4K

Canon ships no H.264 4K on the 5D4 or the 1D X II, which share DIGIC 6+.
That suggests the H.264 block cannot take a 4K frame or its bandwidth at
25p. To settle it, find the encoder's size and level limits in ROM1 (the
width and macroblock-count checks in the H.264 setup path). If 3840 wide
is refused by hardware, stop. If only firmware refuses it, a probe could
encode a single 3840 × 2160 YUV frame from RAM. This needs the private
ROM dump, so it can only be done where that dump is kept.

## Binned 4K

In 1080p the 5D4 reads the full 6720-column width with 3× horizontal
sampling (2232 columns). A binned 4K would need 2× or 1.5× horizontal
sampling, which Canon does not ship. Older cameras switched sampling
through CMOS registers; on the 5D4 the CMOS list is the copy at 0x12F64
that `longrow_probe` already patches and restores. Suggested steps:

1. Compare the CMOS lists of the 1080p and 4K head modes from the five TG
   tables at FEE2DF10..FEE2E110 to find the register that selects 3×.
2. Try 2× in a RAM-only probe with the longrow restore logic, at a short
   row first.

If the sensor offers only 1× and 3×, the closest "binned" result is
in-camera 2:1 downscaling of a 1:1 readout, which costs CPU or EDMAC time.

## Camera MCP service

The service exists (`modules/mcp_usb`, host adapter `tools/camera_mcp`).
Fixes from the December 19 review: `/ML` and `/` are now protected from
rename and delete, string fields are cleared on errors, replies are never
cut short, the worker busy flags no longer leave a gap, and grant expiry
uses the camera clock. Still open:

- The grant HMAC key is the same constant in every build, so the on-camera
  menu profile and "confirm next" are the real protection. A per-camera
  key shown on screen at pairing would fix that.
- The 32-entry idempotency cache never evicts inside a lease, so the 33rd
  write in one session fails.
- About 1.4 MB of static buffers; check the module heap on the camera.

## Before any camera test

Back up the card, keep the previous working build, use a charged battery
and exclusive USB access, and power-cycle by hand if a probe reports a
pinned state. These probes change volatile sensor timing only; none of
them writes ROM, flash or persistent properties.
