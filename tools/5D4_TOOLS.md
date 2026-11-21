# 5D4 Python tools

Run these commands from the repository root with Python 3. The USB tools
target the experimental 5D4 firmware 1.3.3 port. Offline converters can be
used without a connected camera. Paths below are examples, not bundled data.

## Dependencies

```sh
python3 -m pip install pyusb numpy
```

PyUSB also needs a host libusb backend and permission to claim the camera's
PTP interface. Close other applications using the camera and connect exactly
one Canon camera. NumPy is needed by `5d4_mlv_check.py`; the trace decoder,
RAW12 wrapper, EEPROM decoder and Dual Pixel blend use the standard library.
The USB bridge and recorder modules must be built and installed separately;
see the [5D4 guide](../platform/5D4.133/README.md).

## USB diagnostics and downloads

With `rawusb.mo` loaded:

```sh
python3 tools/5d4_raw_usb.py > status.json
python3 tools/5d4_raw_usb.py --logs-dir captures/logs > logs-status.json
python3 tools/5d4_raw_usb.py --mpu-boot captures/MPUBOOT.BIN > boot-status.json
python3 tools/5d4_raw_usb.py --raw-progress > progress.json
```

Create `captures/` before downloading the boot trace. Plain status does not
request Live View or upload files, but the loaded bridge itself installs
experimental control hooks. `--raw-progress` samples the RAW pipeline and
may execute the active reloadable probe. Start movie Live View manually
when investigating its buffers.

For standard Canon files, `5d4_ptp_fetch.py` uses PTP object downloads. MLV
listing/download requires the bridge with MLV capability:

```sh
python3 tools/5d4_ptp_fetch.py --list --pattern '*.MOV'
python3 tools/5d4_ptp_fetch.py --get MVI_0001.MOV --out captures
python3 tools/5d4_ptp_fetch.py --mlv-list
python3 tools/5d4_ptp_fetch.py --mlv-get 0 --out captures
python3 tools/5d4_ptp_fetch.py --rec-logs captures/logs
python3 tools/5d4_ptp_fetch.py --geometry
```

The MLV index is taken from the current `--mlv-list` output. Retrieve every
chunk of a split recording. Downloads check transfer sizes and MLV chunks
use CRC checks. A failed transfer can leave a partial host file; preserve
the camera original. `--geometry --live-view` changes Canon remote mode,
starts Live View, then attempts to stop it and leave remote mode.

Use `--help` for the additional buffer-capture and USB-tracing options.
The custom bridge version must match the tool's capability checks.

## Camera updates and probe execution

These operations change the card or execute code on the camera. Retain the
previous working files before using them:

```sh
python3 tools/5d4_raw_usb.py --upload-module modules/rawusb/build/rawusb.mo
python3 tools/5d4_raw_usb.py --upload-build path/to/5D4-build.zip
make -C modules/rawprobe build/rawprobe.mo
python3 tools/5d4_raw_usb.py --reload-probe modules/rawprobe/build/rawprobe.mo --raw-progress > probe.json
```

Uploads replace card files; restart to load them. `--upload-build` expects
the build ZIP format, not an individual `autoexec.bin`. `--reload-probe`
activates a synchronous `rawprobe.mo` for the current boot. Probe effects
depend on the compiled probe: the RAW probe may install temporary capture
hooks and alter the RAW path. It is not merely a file download.

`--remote-live-view` starts and stops Canon Live View around diagnostics.
Do not combine it with log retrieval or uploads; the parser rejects those
combinations. No command in this guide should be run just to check its syntax
while a camera is connected; use `--help` for that purpose.

## MPU boot trace decoding

```sh
python3 tools/5d4_decode_mpu_boot.py captures/MPUBOOT.BIN > mpu-messages.txt
```

This expects the ML startup recorder's `MPU1` format, containing at most
512 bounded records. It validates record sizes and prints direction and
packet bytes. Other files named MPUBOOT.BIN may have unrelated formats.

## RAW12 burst wrapping and MLV inspection

The RAW12 wrapper expects USB probe JSON containing
`raw_progress.pepper_burst`, plus completed full frames in capture order.
Retrieve those with the matching burst probe and bridge:

```sh
python3 tools/5d4_raw_usb.py --download-burst-dir captures/burst > burst.json
python3 tools/5d4_pepper_to_mlv.py burst.json captures/burst/frame1.raw captures/burst/frame2.raw --output diagnostic.MLV
python3 tools/5d4_mlv_check.py diagnostic.MLV --preview preview.png
```

Use the filenames actually produced by the download. Each input frame must
be exactly 13,333,896 bytes (4104 × 2166 × 12 / 8), with a matching completed
burst record. The wrapper refuses to overwrite its output. Its default CFA
is GBRG and default black level 512 is provisional; set `--cfa`, `--black`
and `--white` from the measured input when appropriate.

The MLV checker reports geometry, frame-number continuity, timestamp deltas,
pixel ranges and distinct-frame count. Preview output is a grayscale green
plane rendering. It loads the entire MLV into RAM; use a complete, manageable
file. Its timing-gap estimate assumes 25 fps, so intentional half-rate output
must be interpreted accordingly. It is not a general decoder for compressed
or arbitrary-bit-depth MLV.

## EEPROM diagnostic decoding

Keep Live View and recording off. Building the probe does not run it:

```sh
make -C modules/eepprobe build/rawprobe.mo
python3 tools/5d4_raw_usb.py --reload-probe modules/eepprobe/build/rawprobe.mo --probe-words 66 > eeprom-rows.json
python3 modules/eepprobe/decode_rows.py eeprom-rows.json eeprom.bin
```

This probe checks ROM signatures and readiness, then reads four bytes per
request. It references no EEPROM write routine, but powers the capture
device during reads. Check the decoder's missing-byte count: it still writes
a 256-byte file with zeros for missing bytes, so file size alone does not
prove a complete dump. EEPROM data may identify a camera; keep raw captures
private unless reviewed and redacted.

## Dual Pixel RAW highlight blending

See [DPRAW_HDR.md](DPRAW_HDR.md) for input preparation and calibration:

```sh
python3 tools/dpraw_hdr.py combined.pgm half.pgm blended.pgm --black 2048 --white 15000 --scale 2 --knee 512
python3 tools/test_dpraw_hdr.py
```

The example levels must be replaced with measured values. Inputs are linear,
aligned, same-shot A+B and A-only Bayer PGM planes. Output is a Bayer plane,
not a metadata-complete DNG or proof of separate A/B analog gains.

## Sharing results

The repository contains source and documentation, not raw firmware dumps,
camera captures or EEPROM contents. Captured files can contain identifiers,
filenames, timestamps and image data. Review those separately before sharing;
the source audit does not certify the privacy of future captures.
