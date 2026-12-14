# 5D Mark IV research

These studies describe experimental work on the 1.3.3 port. For camera
setup, see the [port guide](../../platform/5D4.133/README.md). For commands
that operate on existing files, see the [Python guide](../../tools/5D4_TOOLS.md).

## Split-frame recording

The four studies follow a Bayer frame from compression through recovery.
The experiments run offline. The [stock RAW12 receiver](../../modules/usbraw4/README.rst)
does not enable this recording mode.

| Study | Question |
| --- | --- |
| [Compression](compression.md) | How do the three JPEG planes carry 10-bit samples, and when does precision change? |
| [Buffer management](buffer-management.md) | When is it safe to shrink or release a reservation? |
| [Storage performance](storage-performance.md) | How much headroom does a stalled writer need? |
| [Recording format](recording-format.md) | Which frames can be reconstructed after a missing or damaged band? |

## Image and event measurements

- [RAW color calibration](raw-color-calibration.md) covers Bayer phase, clipping and matrix selection.
- [Manual focus confirmation](manual-focus.md) explains how the tracker distinguishes a contrast peak from a stationary scene.
- [AF event capture](af-events.rst) describes event loss, timing and limits on interpreting lens properties.

## Run the offline checks

Start at the repository root. Use Python 3 with Pillow and NumPy, a C
compiler and libjpeg development files. No camera, ROM or recorded media
is required for these commands.

```sh
python3 modules/usbraw4/tests/wide_research.py
python3 platform/5D4.133/check_fhd.py
```

The [split-frame test](../../modules/usbraw4/tests/wide_research.py)
builds a [packet generator](../../modules/usbraw4/tests/wide_research.c)
and the [decoder](../../tools/5d4_wide_decode.c) in temporary storage.
It exercises the production [recovery script](../../tools/5d4_wide_recover.py)
with shuffled, duplicated and corrupted synthetic bands. It also checks
pool ownership, completion boundaries, quality thresholds and the worked
storage example. The [phase check](../../platform/5D4.133/check_fhd.py)
exercises a synthetic target and reversed patch order. The
[focus study](manual-focus.md#offline-checks) includes two standalone C tests.

These checks establish software behavior for the stated inputs. They do
not measure on-camera image quality, encoder timing or sustained card speed.
