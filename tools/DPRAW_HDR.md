# Full-resolution 5D4 Dual Pixel RAW highlight blend

`dpraw_hdr.py` combines two **undemosaiced**, same-shot Bayer planes from a
5D4 Dual Pixel RAW file: the normal A+B plane and the A-only plane. It keeps
the full pixel grid and replaces clipped highlights with a scaled A-only
reading. This is the existing one-stop optical difference, **not** separate
A/B analog ISO and not a Magic Lantern camera module.

Export both planes as 16-bit big-endian PGM (`P5`, maximum 65535) without
demosaicing, gamma, white balance, or automatic scaling. Verify that they have
the same dimensions, Bayer phase, black level, and alignment. For example:

```
python3 tools/dpraw_hdr.py combined.pgm half.pgm blended.pgm \
  --black 2048 --white 15000 --scale 2 --knee 512
```

Replace the example black and white values with those measured from the input
RAW. Calibrate `--scale` from unsaturated, flat midtones when possible; an
exact factor of two is only an approximation. The output remains a Bayer plane,
not a color image or metadata-complete DNG. Keep the original RAW for color
profiles, CFA pattern, white balance, lens metadata and provenance.

The blend is linear below the white point. It fades from A+B to scaled A-only
over `--knee` code values below the A+B clip threshold. Motion and parallax
between the two photodiode views can leave artifacts near edges. If the A-only
reading also clips, no highlight detail is recovered. No firmware change or
sensor-gain register has been identified that would implement the larger
per-photodiode Dual ISO idea on 5D4 hardware.
