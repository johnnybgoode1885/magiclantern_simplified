# Canon EOS 5D Mark IV 1.3.3 experimental port

This port targets Canon firmware **1.3.3**. Other firmware revisions are not
supported by its hardcoded interfaces. See the [changelog](../../CHANGELOG.md)
and [Python tools guide](../../tools/5D4_TOOLS.md).

## Build

From the repository root, with the existing ML ARM toolchain and build
dependencies installed:

```sh
make -C platform/5D4.133 -j8 build/autoexec.bin
make -C modules/rawusb build/module_complete
make -C modules/raw_video/mlv_lite build/module_complete
make -C modules/mfconf build/module_complete
```

Firmware output is `platform/5D4.133/build/autoexec.bin`. Each module is
written to its own `build/` directory. A firmware build alone does not package
all module files or establish that a camera is ready for installation. Use
an already prepared ML card and retain its previous working build before
testing an update. This guide does not enable camera/card boot flags.

## RAW recording

Load `mlv_lite.mo`, enable RAW video, select Canon **4K 25p** or **1080p 25p**,
and start recording with Canon's Record button. Canon also records its movie.
RAW capture stops when Canon recording stops or RAW video is disabled.

The 4K path saves 4104 × 2166 packed RAW12 with GBRG phase. The 1080p path
uses a 16-bit container and line-skipped geometry. Do not apply a packed
14-bit decoder to either path.

RAW video settings select RAM buffer count, writing during recording,
destination card, 4K output area and half-rate output. Holding frames in RAM
limits 4K clip length; 1080p streams to the card. When possible, the default
destination is the card Canon is not recording to, under `RAW4K/`. The
alternative uses Canon's recording card. Follow the session log for the
actual output path. Large clips continue in `.M00`, `.M01`, and later chunks.

The recording-area setting crops the saved 4K pixels; it does not change
sensor readout. The 5D4 crop-rec backend currently offers OFF only.

Per-session summary and write timings are saved to `ML/LOGS/RAW4K.LOG` and
`RAW4K.CSV`; 1080p capture polls are logged to `FHDPOLL.CSV`. Completion
timing assumptions and sustainable throughput still need camera validation.

## Focus confirmation

Load `mfconf.mo` and enable Focus / MF Confirm in Live View. Turn the focus
ring through best focus so the tracker can learn a contrast peak. This
works from image sharpness rather than a measured focus distance or phase
error. A chipless lens cannot gain viewfinder AF confirmation from this
module. See [validation notes](../../modules/mfconf/VALIDATION.md) for the
provisional image source and host tests.

## Diagnostics

Load `rawusb.mo` for the USB bridge and use the Python tools guide. The bridge
includes experimental local-control hooks and update operations; inspect the
chosen command's effects before using it. Reloadable probes run until return
and must leave no tasks, timers or callbacks behind.

The optional EEPROM probe builds as `rawprobe.mo`. Building it does not
install or run it. EEPROM reads can contain a body identifier. Keep the
results private.
