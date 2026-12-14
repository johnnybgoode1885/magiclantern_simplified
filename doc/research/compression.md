# Carrying 10-bit Bayer samples in a JPEG stream

The experiment uses the three planes of a baseline 4:2:2 JPEG as storage
for Bayer codes. Treating the output as a conventional color photograph
would mix the samples. The [host decoder](../../tools/5d4_wide_decode.c)
reads the component planes directly and emits a mosaic.

## Mapping and reconstruction

For each adjacent pair of pixels, Y carries two upper-bit codes. Cb carries
the even pixel's low byte and Cr the odd pixel's low byte. This accounts
for two Y samples and one sample in each of the other planes. The top and
bottom bands are encoded separately on eight-row boundaries.

The decoder divides the reconstructed Y sample by four, rounds down and
caps the result at three. It combines that value with the corresponding
low byte as `256 × upper + low`. A one-step error in the upper code
therefore shifts the sample by 256 even when the low byte is perfect.

At Y values 4, 8 and 12, rounding can move the decoded value just across
a decision boundary. The decoder reevaluates these samples from the block
coefficients. If the higher-precision estimate lies below the boundary,
it decrements the rounded value before classification. This reduces one
source of error. Quantization still makes the method lossy.

A WJB1 packet contains a full JPEG. For WJS1 the [recovery tool](../../tools/5d4_wide_recover.py)
reconstructs the JPEG around the exact entropy scan. It checks the helper's
Huffman tables and expects byte stuffing with no restart markers. A scan
from a different table set cannot be decoded reliably by assuming this
profile. The [packet CRC](recording-format.md) checks the stored bytes,
independently of reconstruction quality.

## Trading precision for a shorter queue

The [quality controller](../../modules/usbraw4/wide_quality.h) selects a
single factor before either band of a frame begins. The Y table stays at
one. The factor multiplies the low-byte quantization table. Larger factors
can reduce output size at the cost of precision.

| Factor | Pending packets | Age of oldest reservation |
| ---: | ---: | ---: |
| 1 | Default | Default |
| 2 | At least 3 | At least 75 ms |
| 3 | At least 7 | At least 150 ms |
| 4 | At least 13 | At least 250 ms |

For a nonempty queue, use the highest row triggered by **either** column,
then cap it at the configured maximum. An empty queue returns factor 1.
With two packets pending for 160 ms and a cap of 2, age requests factor 3
and the cap reduces it to 2. The separate delayed policy selects factor 2
only when outstanding work reaches 200 ms of age.

## Evaluating the trade-off

Compare a flat field, a ramp crossing each upper-code boundary and a noisy
mosaic at every factor. Count upper-code errors separately from low-byte
error and report packet sizes alongside both. Replay the same sequence
against the [storage model](storage-performance.md). A smaller average
packet can still miss a deadline during a long write stall. Neither the
10-bit input range nor the 16-bit output container establishes ten bits
of effective precision.
