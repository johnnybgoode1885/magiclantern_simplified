# Manual focus confirmation on the 5D Mark IV

The [focus module](../../modules/mfconf/mfconf.c) estimates sharpness
from Live View. A lens without electrical contacts can still produce a
contrast peak. This method cannot supply a focus distance, a phase error
or optical viewfinder confirmation.

## Measurement and decision

The [tracker](../../modules/mfconf/focus_state.h) samples a central box
in a UYVY image. It compares luma values two pixels apart horizontally
and vertically and normalizes the gradient score by brightness. The
sampler also reports mean luma and a hash for detecting a frozen image.

As the ring turns, the tracker remembers a slowly decaying peak and floor.
A roughly 15% swing is required before confirmation. This prevents a
static high-contrast subject from confirming immediately. After a peak,
the score must settle close enough to it. The wider exit tolerance
prevents small fluctuations from repeatedly changing the indicator.
A large brightness change resets the comparison.

The 5D4 backend uses a completed Imac1 preview from the core. Opening
the menu pauses sampling, so **Image source** shows the last observation.
Use idle movie Live View on the internal display. The 4K preview layout
still needs hardware confirmation. Earlier assumptions about a generic
panel buffer are obsolete.

## Offline checks

Run these commands from the repository root with a host C compiler.

```sh
cc modules/mfconf/tests/state_test.c -o mfconf_state
./mfconf_state
cc modules/mfconf/tests/measure_test.c -o mfconf_measure
./mfconf_measure
```

The [state test](../../modules/mfconf/tests/state_test.c) covers a static
scene, crossing the peak, returning to it, hysteresis and exposure changes.
The [measurement test](../../modules/mfconf/tests/measure_test.c) adds blur
and noise to synthetic UYVY frames. Sharpness should fall with increasing
blur and confirmation should return at the sharp end of the sequence.
Neither test establishes the pixel layout of a live camera feed.
