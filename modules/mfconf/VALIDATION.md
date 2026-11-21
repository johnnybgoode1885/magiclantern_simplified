# mfconf: 5D4 manual focus confirmation, validation notes

Target: Canon EOS 5D Mark IV, firmware 1.3.3 (LOGS/ROM1.BIN,
SHA-256 f8c99dda…e159, FE000000 = file offset 0).

## What changed from the earlier `mfconfirm` scaffold (2026-11-21)

The earlier scaffold is not included in this repository.
It could never work:

1. Both measurement backends (`mf_5d4_pdaf_read`, `mf_5d4_dpaf_read`) were
   hardcoded to return "unavailable", and the menu always showed NOT WORKING.
2. Its keypress callback returned `CBR_RET_CONTINUE` (0). For `CBR_KEYPRESS`,
   0 means "handled, stop": with the module enabled-and-loaded, every button
   event was swallowed before Canon/ML saw it.
3. The 9-character name `mfconfirm.mo` is rejected by the USB updater and is
   outside the 8.3 names other ML modules use, so it was likely never
   installed (`--skip-long-names` drops it).
4. Nothing was drawn; direction, focal length and aperture settings were unused.

The new module (`mfconf`) uses Live View contrast instead of phase data:
sharpness = mean 2-pixel luma gradient in a centre box, normalised by mean
luma; a tracker remembers the best value while the ring is turned and
confirms when the image returns within the tolerance of it (with hysteresis,
a minimum peak/floor swing of 15%, and reset on >25% brightness change).

## Why not viewfinder (PDAF) or Dual Pixel AF data

No read-only PDAF or DPAF phase measurement is known on 5D4 1.3.3, and
Canon does not run viewfinder AF measurement without a reporting lens. A
chipless lens therefore cannot get viewfinder confirmation from ML today; an
AF-confirm chip adapter is the hardware option. Contrast in Live View needs
no lens data, so no focal length / aperture chooser is needed.

## Live View image source (graded)

- **Statically traced:** `DebugDisp_Stat`-style dumper at FE0EB20C (file
  0xEB20C) calls FE110A40, which returns `*(0x6CA8)` (literal at FE110E30).
  It prints `PanelImgVramAddr.pReady` from +0x74 and `.pActive` from +0x78
  (format strings at FE0EB988/FE0EB9B0, block header FE0EB9D8), and
  `LocalDispImgInfo.WholeVramWidth/Height` from +0x94/+0x98. Same offsets as
  the 80D (`DV_VRAM_ACTIVE`) in this tree.
- **Emulator observation (QEMU, Canon GUI, not Live View):** `*(0x6CA8)` =
  0x0071D7A0; +0x6C..+0x78 all 0x01000000 (the "no image" sentinel also used
  on DIGIC 7/8); OSD at 0x4132C500, 960x600. QEMU cannot enter Live View, so
  the in-LV values are unobserved.
- **Not verified on hardware:** the pActive address in Live View, its pixel
  format (assumed UYVY 4:2:2 like other ML cameras), and width/height.

The ML core's own `YUV422_LV_BUFFER_DISPLAY_ADDR` for 5D4 is 0, so
`get_yuv422_vram()` returns NULL and ML focus peaking/zebras cannot see the
image either. The module reads the VRAMCTRL pointer itself and only falls
back to the core buffer when that fails. A frozen-buffer check reports
"no LV image" if the samples do not change for ~2 s.

## Tests run

- `tests/state_test.c` (tracker logic) and `tests/measure_test.c` (synthetic
  UYVY focus rack with box-blur defocus and noise): pass on the host.
  Score falls monotonically with blur (1996 at 0 px → 161 at 8 px); no
  confirmation at blur ≥ 2 px; confirmation ~2 samples after stopping at focus.
- Cross-compiled with the ML module build; all imports present in
  `platform/5D4.133/build/5D4_133.sym`.

## On-camera check (needs a run on the 5D4)

1. Load the module, enable Focus → MF Confirm, enter Live View.
2. In the submenu, "Image source" should read `5D4 panel` with a non-zero
   address and a plausible size (e.g. 720x480 or similar). Note the values.
3. Point at a detailed target, turn the focus ring slowly through focus. The
   "Score (debug)" value should rise and fall with focus, and the box should
   go green at best focus. Repeat in movie mode and at x5/x10 magnification.
4. If the source is `none` or the label says `no LV image`, note the help-line
   VRAMCTRL values; pActive may sit at +0x74 (pReady) or the image may be at
   LocalDispImgInfo.pVramAddress (+0x90).
5. Turn the module off and confirm the overlay is cleared and buttons work.
