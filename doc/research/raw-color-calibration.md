# RAW color calibration on the 5D Mark IV

## Matrix and sample layout

The core and the FHD USB and 4K Pepper exporters use the 5D4 D65 matrix
from the [camera database](../../modules/raw_video/mlv_rec/dng/camera_id.h).
RAWI carries one matrix. Its first slot therefore holds the database's
second matrix with illuminant 21. This affects exported metadata and
does not modify existing clips.

| Input | Bayer phase | Interpretation |
| --- | --- | --- |
| Full HD lossless | RGGB | 14-bit codes have a ceiling of 16383 |
| 1824 × 774 preview | RGGB, provisional | A 16-bit container alone does not establish a white level |
| 4K Pepper | GBRG | 12-bit codes have a ceiling of 4095 |

In 14-bit Photo Live View the estimator looks for dark samples across all
four Bayer phases at the top border and retries if the check fails.
An isolated highlight peak needs matching same-color neighbors on
multiple rows to supply a preview white level. The fallback is 16200.
The border and clipping assumptions still require camera validation.

## Phase and clipping checks

The [FHD checker](../../platform/5D4.133/check_fhd.py) compares the mean
top-left and bottom-right samples of Bayer cells after subtracting 2048.
With a suitable target the ratio increases from blue to neutral to warm.
This checks the ordering of the two diagonal colors. It cannot identify
a complete camera profile.

Run `python3 platform/5D4.133/check_fhd.py` from the repository root with
NumPy for a synthetic check. The reversed target must fail the ordering test.

For optional capture validation, supply the [fixture layout](../../platform/5D4.133/fixtures.md)
and the three patch centers in Bayer-cell coordinates, in blue, neutral,
warm order. Replace the illustrative coordinates with the actual centers.

```sh
python3 platform/5D4.133/check_fhd.py fixtures --patches 32 32 64 32 96 32
```

The checker builds the [bundled LJ92 decoder](../../modules/raw_video/mlv_rec/lj92.c)
with a C compiler. It samples frames 0 and 30 of the calibration clip
and counts values at the 14-bit ceiling. For the unpacked clip it reports
the highest observed code and its frequency. Supply `--expected` followed
by the clipped count, unpacked peak and peak count to check a trusted
reference. Keep the actual clips and measured reference values private.
